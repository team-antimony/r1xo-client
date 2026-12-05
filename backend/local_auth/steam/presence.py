"""Change-only Steam rich presence.

The Discord component (``src/client/component/discord.c``) sends only a changed
activity; Steam is given the same treatment so the worker does not call into the
SDK on every frame. Keys are namespaced: ``r1xo`` marks an r1xo player and
``connect`` carries the join line.
"""


class Presence:
    def __init__(self):
        self._wanted = {}
        self._sent = {}

    def set(self, key, value=None):
        """Remember a key; an empty value removes it. -> True when it changed."""
        value = '' if value is None else str(value)
        old = self._wanted.get(key, '')
        if value == old:
            return False
        if value:
            self._wanted[key] = value
        else:
            self._wanted.pop(key, None)
        return True

    def refresh(self):
        """Move the wanted values into ``dirty``; every key is written once."""
        dirty = []
        for key, value in self._wanted.items():
            if self._sent.get(key) != value:
                dirty.append((key, value))
        for key in list(self._sent):
            if key not in self._wanted:
                dirty.append((key, None))
        return dirty

    def apply(self, api):
        """Send the dirty keys through ``api`` (SteamApi or a fake); -> count sent."""
        sent = 0
        for key, value in self.refresh():
            if value is None:
                api.clear_presence(key)
                self._sent.pop(key, None)
            else:
                api.set_presence(key, value)
                self._sent[key] = value
            sent += 1
        return sent

    def clear(self, api):
        """Clear every key this presence has sent."""
        for key in list(self._sent):
            api.clear_presence(key)
        self._sent.clear()

    def values(self):
        return dict(self._sent)

"""Demonware profiles service (8) for the CoD Online 3.19.26.22 client: the player's public profile.

The 3.19 client keeps its whole playerdata (classes, loadouts, onboarding flags: mp/playerdata.def, 32,764
bytes) in its Demonware public profile, class dwProfile:
- task 3 setPublicInfo uploads it: u32 save counter, u32 compressed flag, u32 1, u32 checksum of the data,
  blob (the zlib-compressed buffer, at most 32 KB), then the definition's network fields (int32 ...)
  (dwProfile::serialize 0x7F60E0, base bdProfileInfo::serialize 0xB9B4C0);
- task 1 getPublicInfos(u64 user ids) reads it back: one bdProfileInfo record per profile found, the user id as a
  tagged u64 followed by exactly what setPublicInfo sent (bdProfileInfo::deserialize 0xB9B520 -> u64 at +16, u32 at
  +32; dwProfile::deserialize 0x7F6330 checks the checksum against the inflated data).
The backend answered task 1 with no record and dropped every upload, so each login started from a blank profile:
the classes reset and the onboarding came back. Uploads are now kept per user under state/dwprofiles and served
back. A missing user can fall back to a local, untracked `data/319/playerdata_seed.bin` record (see
classseed319.py) so a first login gets a valid class layout. QA 3.3.3.3 is left alone: r1-mod keeps its
playerdata in a local file (playerdata.c).
"""
import os
from pathlib import Path
import struct

from .frames import TAG_UINT64, w_u64

PROFILES_SERVICE = 8
GET_PUBLIC_INFOS_TASK = 1
SET_PUBLIC_INFO_TASK = 3


def _record_args(args):
    """The setPublicInfo arguments without the 0 that ends a request, or None when they do not look like a
    dwProfile (u32 counter, u32 flag, u32 1, u32 checksum, blob ...)."""
    if len(args) < 26 or args[0] != 8 or args[5] != 8 or args[10] != 8 or args[15] != 8 or args[20] != 19:
        return None
    return args[:-1] if args.endswith(b'\x00') else args


def _record_shape(data):
    """True when `data` looks like the stored setPublicInfo record (without the trailing 0)."""
    if len(data) < 26 or data[0] != 8 or data[5] != 8 or data[10] != 8 or data[15] != 8 or data[20] != 19:
        return False
    if data[21] != 8:
        return False
    length = struct.unpack_from('<I', data, 22)[0]
    return 26 + length <= len(data)      # definition fields may follow the blob


def _user_ids(args):
    """The tagged u64 user ids of a getPublicInfos request (other tags end the list)."""
    ids, offset = [], 0
    while offset + 9 <= len(args) and args[offset] == TAG_UINT64:
        ids.append(struct.unpack_from('<Q', args, offset + 1)[0])
        offset += 9
    return ids


class DwProfileStore:
    def __init__(self, root, *, seed_path=None):
        self.root = Path(root)
        self.seed_path = Path(seed_path) if seed_path else None
        self._seed = False

    def _seed_record(self):
        """An optional local 3.19 public-profile record for a first login; game-derived, untracked."""
        if self._seed is not False:
            return self._seed
        self._seed = None
        if self.seed_path and self.seed_path.is_file():
            data = self.seed_path.read_bytes()
            if _record_shape(data):
                self._seed = data
        return self._seed

    def _path(self, user_id):
        return self.root / ('%016x.bin' % (user_id & 0xFFFFFFFFFFFFFFFF))

    def save(self, user_id, args):
        """-> log note; keeps the record of a setPublicInfo request for user_id."""
        record = _record_args(args)
        if record is None:
            return {'stored': False, 'reason': 'not a dwProfile record', 'bytes': len(args)}
        self.root.mkdir(parents=True, exist_ok=True)
        path = self._path(user_id)
        temporary = path.with_suffix('.tmp')
        temporary.write_bytes(record)
        os.replace(temporary, path)
        counter = struct.unpack_from('<I', record, 1)[0]
        return {'stored': True, 'bytes': len(record), 'counter': counter}

    def results(self, args):
        """-> (results, log note) for a getPublicInfos request: a record per requested user with a stored profile.

        A missing per-user profile falls back to the optional local seed, so a fresh login gets a
        valid class layout instead of a blank one. The seed is local, game-derived and untracked.
        """
        results, found, seeded = [], [], []
        seed = self._seed_record()
        requested = _user_ids(args)
        for user_id in requested:
            path = self._path(user_id)
            if path.is_file():
                results.append(w_u64(user_id) + path.read_bytes())
                found.append('%016x' % user_id)
            elif seed is not None:
                results.append(w_u64(user_id) + seed)
                seeded.append('%016x' % user_id)
        return tuple(results), {'requested': len(requested), 'found': found, 'seeded': seeded}

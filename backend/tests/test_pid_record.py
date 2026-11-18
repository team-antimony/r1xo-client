import os
import tempfile
import unittest

from local_auth.server import pid_record_path, remove_pid_record, write_pid_record


class PidRecordTests(unittest.TestCase):
    def test_record_names_this_process_and_is_removed_only_by_it(self):
        with tempfile.TemporaryDirectory() as state:
            path = write_pid_record(state, 8443, started=1800000000)
            self.assertEqual(path, pid_record_path(state, 8443))
            self.assertEqual(path.read_text(), '%d 1800000000\n' % os.getpid())
            remove_pid_record(state, 8443)
            self.assertFalse(path.exists())
            write_pid_record(state, 8443, pid=1, started=0)  # another backend's record stays
            remove_pid_record(state, 8443)
            self.assertTrue(path.exists())

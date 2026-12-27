"""Telemetry unit tests use a stand-in subprocess. No GPU or driver is needed."""
import unittest
from unittest.mock import Mock

from nvidia_guard import NvidiaGuard


class GuardTests(unittest.TestCase):
    def test_preflight(self):
        guard = NvidiaGuard(36)
        guard.recent.extend([2] * 15 + [20])
        with self.assertRaises(TimeoutError):
            guard.wait_idle(0)
        guard.recent.extend([13] * 16)
        with self.assertRaises(TimeoutError):
            guard.wait_idle(0)
        guard.recent.extend([12] * 16)
        guard.wait_idle(0)

    def test_stop_and_report(self):
        guard = NvidiaGuard(34)
        child = Mock()
        child.poll.return_value = None
        guard.attach(child)
        guard.read(["0, 10", "0, 33", "0, 34"])
        child.kill.assert_called_once_with()
        self.assertEqual(guard.samples, [10, 33, 34])
        with self.assertRaisesRegex(RuntimeError, "34%"):
            guard.check()

    def test_counter_unavailable(self):
        for stream in ([], ["0, N/A"], ["0, 12", "1, 11"]):
            with self.subTest(stream=stream):
                guard = NvidiaGuard(34)
                guard.read(stream)
                with self.assertRaisesRegex(RuntimeError, "nvidia-smi"):
                    guard.wait_idle(0)

    def test_never_stop_a_finished_child(self):
        guard = NvidiaGuard(34)
        child = Mock()
        child.poll.return_value = 0
        guard.attach(child)
        guard.read(["0, 45"])
        child.kill.assert_not_called()
        self.assertEqual(guard.samples, [])


if __name__ == "__main__":
    unittest.main()

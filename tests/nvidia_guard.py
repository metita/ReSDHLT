"""Optional device-wide telemetry for a single NVIDIA board on the test host."""
from collections import deque
from contextlib import contextmanager
import subprocess
import threading
import time


class NvidiaGuard:
    interval_ms = 125

    def __init__(self, limit):
        self.limit = limit
        self.condition = threading.Condition()
        self.recent = deque(maxlen=16)
        self.samples = []
        self.child = None
        self.failure = None
        self.stopping = False

    def _fail(self, message):
        if self.stopping or self.failure:
            return
        self.failure = message
        if self.child is not None and self.child.poll() is None:
            self.child.kill()
        self.condition.notify_all()

    def read(self, stream):
        try:
            for line in stream:
                index, pct = map(int, line.split(","))
                if index != 0 or not 0 <= pct <= 100:
                    raise ValueError("expected a single reporting GPU")
                with self.condition:
                    if self.stopping:
                        return
                    self.recent.append(pct)
                    if self.child is not None and self.child.poll() is None:
                        self.samples.append(pct)
                        if pct >= self.limit:
                            self._fail(f"stopped RAD at {pct}% device utilization (limit {self.limit}%)")
                    self.condition.notify_all()
        except (OSError, ValueError) as exc:
            with self.condition:
                self._fail(f"invalid nvidia-smi data ({exc})")
        finally:
            with self.condition:
                self._fail("nvidia-smi exited unexpectedly")

    def wait_idle(self, timeout=240):
        start = time.monotonic()
        with self.condition:
            while True:
                if self.failure:
                    raise RuntimeError(self.failure)
                elapsed = time.monotonic() - start
                if (len(self.recent) == self.recent.maxlen and max(self.recent) <= self.limit * 0.55
                        and 3 * sum(self.recent) <= self.limit * len(self.recent)):
                    return round(elapsed, 3)
                if elapsed >= timeout:
                    raise TimeoutError("no quiet GPU interval before RAD")
                self.condition.wait(timeout - elapsed)

    def attach(self, child):
        with self.condition:
            self.child = child
            if self.failure:
                child.kill()
                raise RuntimeError(self.failure)

    def communicate(self, child, timeout):
        # A stalled counter must not silently leave a long benchmark unguarded.
        deadline = time.monotonic() + timeout
        last_count = len(self.samples)
        while True:
            try:
                return child.communicate(timeout=min(5, max(0, deadline - time.monotonic())))
            except subprocess.TimeoutExpired:
                if time.monotonic() >= deadline:
                    raise
                with self.condition:
                    if len(self.samples) == last_count:
                        self._fail("nvidia-smi stopped reporting during RAD")
                    last_count = len(self.samples)

    def check(self):
        with self.condition:
            self.child = None
            if self.failure:
                raise RuntimeError(self.failure)


@contextmanager
def monitor_nvidia(limit):
    """Start outside the timer. Only the attached benchmark child can be stopped."""
    if not limit:
        yield None
        return
    guard = NvidiaGuard(limit)
    command = ["nvidia-smi", "--query-gpu=index,utilization.gpu", "--format=csv,noheader,nounits",
               "-lms", str(guard.interval_ms)]
    with subprocess.Popen(command, stdout=subprocess.PIPE, text=True) as monitor:
        reader = threading.Thread(target=guard.read, args=(monitor.stdout,), daemon=True)
        reader.start()
        try:
            yield guard
        finally:
            with guard.condition:
                guard.stopping = True
                guard.child = None
            monitor.terminate()
            monitor.wait()
            reader.join()

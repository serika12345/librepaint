#!/usr/bin/env python3
"""Hold an exclusive lock on a build tree while one process lives.

usage: hold-build-lock.py <lock-file> <owner-pid>

The script takes an exclusive flock(2) lock on <lock-file> and keeps it until
the owner process has exited.  It reports on standard output: "waiting" when
another holder owns the lock, then "locked", or "error <message>".  Taking the
lock updates the modification time of <lock-file>, which worktree-gc.py reads
as the last use of the build tree.  Only this process opens the lock file, so
a daemon that a build starts, such as the adb server, does not inherit the
lock.  The owner counts as exited as soon as it terminates, before its parent
collects it: a parent that reads the owner's output to the end before it
waits would otherwise wait forever.
"""

import fcntl
import os
import select
import sys

POLL_SECONDS = 0.5


class ExitWatch:
    """Wait for the termination of another process."""

    def __init__(self, pid):
        self.pid = pid
        self.descriptor = None
        self.queue = None
        if hasattr(os, "pidfd_open"):
            try:
                self.descriptor = os.pidfd_open(pid)
            except ProcessLookupError:
                self.descriptor = -1
            except OSError:
                self.descriptor = None
        elif hasattr(select, "kqueue"):
            self.queue = select.kqueue()
            event = select.kevent(
                pid,
                filter=select.KQ_FILTER_PROC,
                flags=select.KQ_EV_ADD | select.KQ_EV_ONESHOT,
                fflags=select.KQ_NOTE_EXIT,
            )
            try:
                self.queue.control([event], 0, 0)
            except ProcessLookupError:
                self.queue = None
                self.descriptor = -1

    def exited(self, timeout):
        """Return whether the process terminated within timeout seconds."""
        if self.descriptor == -1:
            return True
        if self.descriptor is not None:
            ready, _, _ = select.select([self.descriptor], [], [], timeout)
            return bool(ready)
        if self.queue is not None:
            return bool(self.queue.control(None, 1, timeout))
        # Without process descriptors a terminated process that its parent
        # has not collected still counts as running.
        try:
            os.kill(self.pid, 0)
        except ProcessLookupError:
            return True
        except PermissionError:
            pass
        select.select([], [], [], timeout)
        return False


def report(message):
    print(message, flush=True)


def try_lock(handle):
    try:
        fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        return False
    return True


def main(argv):
    if len(argv) != 3 or not argv[2].isdigit():
        report("error usage: hold-build-lock.py <lock-file> <owner-pid>")
        return 2
    # Keep none of the owner's pipes open: a parent that reads them to the end
    # would wait for this process.
    os.closerange(3, min(os.sysconf("SC_OPEN_MAX"), 65536))
    path = argv[1]
    owner = ExitWatch(int(argv[2]))
    try:
        handle = open(path, "a", encoding="utf-8")
    except OSError as error:
        report("error %s" % error)
        return 1
    with handle:
        if not try_lock(handle):
            report("waiting")
            while not try_lock(handle):
                if owner.exited(POLL_SECONDS):
                    return 1
        try:
            os.utime(path, None)
        except OSError:
            pass
        report("locked")
        while not owner.exited(POLL_SECONDS):
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

"""Starts the app as a worker process, the way NArchiveClient does, and checks its results and its rights.

Usage: python worker_check.py <executable of the app>
"""

import os
import struct
import subprocess
import sys
import tempfile
import zipfile

FINISHED = 2
TEXT = b"hello " * 1000


def pack_string(text):
    data = text.encode("utf-16-be")
    return struct.pack(">I", len(data)) + data


def read_message(pipe):
    size = struct.unpack("<I", pipe.read(4))[0]
    return pipe.read(size)


def check_rights_linux(pid, target):
    with open(f"/proc/{pid}/status", encoding="ascii") as file:
        status = dict(line.rstrip("\n").split(":\t", 1) for line in file if ":\t" in line)
    assert status["NoNewPrivs"].strip() == "1", "no_new_privs is not set"
    assert status["Seccomp"].strip() == "2", "seccomp is not active"


def check_rights_windows(pid, target):
    import ctypes
    from ctypes import wintypes

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    security = ctypes.WinDLL("advapi32", use_last_error=True)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    security.OpenProcessToken.argtypes = [wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE)]
    security.GetTokenInformation.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]
    security.GetSidSubAuthorityCount.restype = ctypes.POINTER(ctypes.c_ubyte)
    security.GetSidSubAuthorityCount.argtypes = [ctypes.c_void_p]
    security.GetSidSubAuthority.restype = ctypes.POINTER(wintypes.DWORD)
    security.GetSidSubAuthority.argtypes = [ctypes.c_void_p, wintypes.DWORD]

    process = kernel.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    token = wintypes.HANDLE()
    assert process and security.OpenProcessToken(process, 0x8, ctypes.byref(token)), ctypes.get_last_error()
    buffer = ctypes.create_string_buffer(256)
    size = wintypes.DWORD()
    assert security.GetTokenInformation(token, 25, buffer, len(buffer), ctypes.byref(size)), ctypes.get_last_error()
    sid = ctypes.cast(buffer, ctypes.POINTER(ctypes.c_void_p))[0]
    level = security.GetSidSubAuthority(sid, security.GetSidSubAuthorityCount(sid)[0] - 1)[0]
    low = 0x1000
    if target:
        assert level > low, "the worker could not write"
    else:
        assert level == low, f"the integrity level is {level:#x}"


def run(program, archive, target):
    worker = subprocess.Popen([program, "--archive-worker"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    request = pack_string(archive) + pack_string(target) + pack_string("") + pack_string("en-us") + pack_string("") + b"\x00"
    worker.stdin.write(struct.pack("<I", len(request)) + request)
    worker.stdin.flush()
    messages = []
    while not messages or messages[-1][0] < FINISHED:
        messages.append(read_message(worker.stdout))
    assert messages[-1][0] == FINISHED, messages[-1]
    # The worker is still there: it ends when the pipe is closed.
    if sys.platform == "win32":
        check_rights_windows(worker.pid, target)
    elif sys.platform == "linux":
        check_rights_linux(worker.pid, target)
    _, errors = worker.communicate(timeout=30)
    assert worker.returncode == 0, (worker.returncode, errors)
    assert b"not restricted" not in errors, errors
    return messages


def main():
    program = os.path.abspath(sys.argv[1])
    with tempfile.TemporaryDirectory() as folder:
        os.environ["NOADZIP_HOME"] = os.path.join(folder, "home")
        archive = os.path.join(folder, "a.zip")
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as file:
            file.writestr("folder/text.txt", TEXT)
        listed = run(program, archive, "")
        assert any("folder/text.txt".encode("utf-16-be") in message for message in listed), listed
        target = os.path.join(folder, "out")
        run(program, archive, target)
        with open(os.path.join(target, "folder", "text.txt"), "rb") as file:
            assert file.read() == TEXT
    print("worker: ok")


if __name__ == "__main__":
    main()

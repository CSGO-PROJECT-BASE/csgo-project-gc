"""Holds the next program that opens a file, for the quit timer's "stuck disk" test (29 Dec 2026).

  python hold_file_open_test.py <file> <seconds>

Uses Windows' own file hold (an oplock): when another program opens the file,
Windows makes it wait until this tool lets go. The game is not touched. The file
is never written or changed here. Test copy only. Prints HELD, ASKED and LET GO
with the time; Ctrl+C or the end of this tool lets go at once.
"""
import ctypes as C, sys, time
from ctypes import wintypes as W
k = C.WinDLL('kernel32', use_last_error=True)
class OVERLAPPED(C.Structure):
    _fields_ = [('a', C.c_void_p), ('b', C.c_void_p), ('o', C.c_ulonglong), ('hEvent', W.HANDLE)]
k.CreateFileW.restype = W.HANDLE
k.CreateFileW.argtypes = [W.LPCWSTR, W.DWORD, W.DWORD, C.c_void_p, W.DWORD, W.DWORD, W.HANDLE]
k.CreateEventW.restype = W.HANDLE
k.DeviceIoControl.argtypes = [W.HANDLE, W.DWORD, C.c_void_p, W.DWORD, C.c_void_p, W.DWORD, C.c_void_p, C.POINTER(OVERLAPPED)]
k.WaitForSingleObject.argtypes = [W.HANDLE, W.DWORD]
k.CloseHandle.argtypes = [W.HANDLE]
say = lambda t: print(time.strftime('%H:%M:%S'), t, flush=True)
path, seconds = sys.argv[1], float(sys.argv[2])
# attributes only, everything shared, OPEN_EXISTING, FILE_FLAG_OVERLAPPED
h = k.CreateFileW(path, 0x80, 7, None, 3, 0x40000000, None)
if h in (None, W.HANDLE(-1).value):
    sys.exit('cannot open: %d' % C.get_last_error())
o = OVERLAPPED(); o.hEvent = k.CreateEventW(None, True, False, None)
FSCTL_REQUEST_BATCH_OPLOCK = 0x00090008
if k.DeviceIoControl(h, FSCTL_REQUEST_BATCH_OPLOCK, None, 0, None, 0, None, C.byref(o)) or C.get_last_error() != 997:
    sys.exit('no hold given: %d (is the file open somewhere?)' % C.get_last_error())
say('HELD, waiting for a program to open it')
while k.WaitForSingleObject(o.hEvent, 200) == 258:
    pass
say('ASKED, holding for %.0f s' % seconds)
time.sleep(seconds)
k.CloseHandle(h)
say('LET GO')

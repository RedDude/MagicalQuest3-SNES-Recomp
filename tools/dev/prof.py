"""Sampling profiler for a running build (Windows): prof.py EXE_PATH [seconds] [lines]
Attaches to the process started from EXE_PATH, stops its busiest thread about
every 2 ms and counts the function it is in. The exe must keep its symbols."""
import bisect, collections, ctypes as C, os, subprocess, sys, time
from ctypes import wintypes as W
exe = os.path.abspath(sys.argv[1]); secs = float(sys.argv[2]) if len(sys.argv) > 2 else 8
by_line = int(sys.argv[3]) if len(sys.argv) > 3 else 0
k = C.WinDLL('kernel32', use_last_error=True); ps = C.WinDLL('psapi')
for f in ('OpenProcess', 'OpenThread', 'CreateToolhelp32Snapshot'): getattr(k, f).restype = W.HANDLE
for f, n in (('SuspendThread', 1), ('ResumeThread', 1), ('CloseHandle', 1)): getattr(k, f).argtypes = [W.HANDLE]
class TE(C.Structure): _fields_ = [('sz', W.DWORD), ('u', W.DWORD), ('tid', W.DWORD), ('pid', W.DWORD), ('p', W.LONG), ('d', W.LONG), ('f', W.DWORD)]
pid = None; t0 = time.time()
k.QueryFullProcessImageNameW.argtypes = [W.HANDLE, W.DWORD, W.LPWSTR, C.POINTER(W.DWORD)]
while not pid and time.time() - t0 < 10:
    a = (W.DWORD * 4096)(); n = W.DWORD(); ps.EnumProcesses(a, C.sizeof(a), C.byref(n))
    for p in a[:n.value // 4]:
        h = k.OpenProcess(0x1410, 0, p)
        if not h: continue
        b = C.create_unicode_buffer(1024); l = W.DWORD(1024)
        if k.QueryFullProcessImageNameW(h, 0, b, C.byref(l)) and os.path.normcase(b.value) == os.path.normcase(exe): pid, hp = p, h; break
        k.CloseHandle(h)
if not pid: sys.exit('not running')
time.sleep(float(os.environ.get('PROF_WAIT', 3)))
m = (C.c_void_p * 1)(); n = W.DWORD(); ps.EnumProcessModules.argtypes = [W.HANDLE, C.c_void_p, W.DWORD, C.c_void_p]
ps.EnumProcessModules(hp, m, 8, C.byref(n)); base = m[0]
snap = k.CreateToolhelp32Snapshot(4, 0); te = TE(); te.sz = C.sizeof(te); th = []
ok = k.Thread32First(W.HANDLE(snap), C.byref(te))
while ok:
    if te.pid == pid: th.append(k.OpenThread(0x5A, 0, te.tid))
    ok = k.Thread32Next(W.HANDLE(snap), C.byref(te))
def cpu(h):
    t = [C.c_ulonglong() for _ in range(4)]; k.GetThreadTimes(W.HANDLE(h), *[C.byref(x) for x in t]); return t[2].value + t[3].value
c0 = [cpu(h) for h in th]; time.sleep(.5); d = [cpu(h) - c for h, c in zip(th, c0)]
print('threads, % of a core:', sorted((round(x / 50000) for x in d), reverse=True)[:6]); h = th[d.index(max(d))]
raw = C.create_string_buffer(1232 + 16); ctx = (C.addressof(raw) + 15) & ~15
gp = []; val = C.c_uint32()
gsym = [l.split() for l in subprocess.run(['nm', exe], capture_output=True, text=True).stdout.splitlines() if l.endswith(' g_interp816_cur_pc')]
gadr = int(gsym[0][0], 16) - 0x140000000 + base if gsym else 0
k.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p]
ips = []; t0 = time.time(); k.GetThreadContext.argtypes = [W.HANDLE, C.c_void_p]
while time.time() - t0 < secs:
    C.c_uint32.from_address(ctx + 0x30).value = 0x100001
    if k.SuspendThread(h) == 0xFFFFFFFF: break
    if k.GetThreadContext(h, ctx): ips.append(C.c_uint64.from_address(ctx + 0xF8).value)
    if gadr and k.ReadProcessMemory(hp, gadr, C.byref(val), 4, None): gp.append(val.value)
    k.ResumeThread(h); time.sleep(.001)
sy = []
for l in subprocess.run(['nm', exe], capture_output=True, text=True).stdout.splitlines():
    q = l.split()
    if len(q) == 3 and q[1] in 'tT': sy.append((int(q[0], 16), q[2]))
sy.sort(); ad = [s[0] for s in sy]; ib = 0x140000000; c = collections.Counter(); pc = collections.Counter()
for ip in ips:
    v = ip - base + ib; i = bisect.bisect(ad, v) - 1
    name = sy[i][1] if 0 <= ip - base < 0x4000000 and i >= 0 else '(system)'
    c[name] += 1; pc[(name, v)] += 1
print(len(ips), 'samples')
for n, v in c.most_common(28): print('%5.1f%%  %s' % (100 * v / len(ips), n))
if by_line:
    for (n, v), q in pc.most_common(by_line): print('%5.1f%% %x %s' % (100 * q / len(ips), v, n))
if os.environ.get('PROF_GUEST'):        # the game's own code the interpreter is in, by 64 bytes
    g = collections.Counter(p >> 6 << 6 for p in gp)
    print('guest:', ' '.join('%06X:%.1f' % (a, 100 * v / len(gp)) for a, v in g.most_common(int(os.environ['PROF_GUEST']))))

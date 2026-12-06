"""Run the differential test over many functions (first invocation of each)."""
import subprocess, sys, os
exe, gamedir = sys.argv[1], sys.argv[2]
funcs = [l.strip() for l in open(sys.argv[3]) if l.strip()]
env = dict(os.environ, PFD_HEADLESS='1', PFD_SCRIPT=os.environ.get('PFD_DIFF_SCRIPT', '20000:fe'))
here = os.path.dirname(__file__)
for f in funcs:
    for p in ('/tmp/pre.bin', '/tmp/post.bin'):
        if os.path.exists(p): os.remove(p)
    e = dict(env, PFD_DIFF='%s:1' % f)
    try: subprocess.run([exe, gamedir], env=e, capture_output=True, timeout=40)
    except subprocess.TimeoutExpired: print(f, 'TIMEOUT'); continue
    if not os.path.exists('/tmp/post.bin'): print(f, 'no snapshot'); continue
    r = subprocess.run([sys.executable, os.path.join(here, 'difftest.py'), '/tmp/pre.bin', '/tmp/post.bin', f], capture_output=True, text=True)
    last = r.stdout.strip().splitlines()
    tag = {0: 'MATCH', 1: 'MISMATCH', 2: 'inconclusive'}.get(r.returncode, 'error')
    print(f, tag, '' if r.returncode == 0 else ' | '.join(last[-6:]), flush=True)

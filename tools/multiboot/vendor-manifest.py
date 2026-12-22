# Read-only manifest of an ext4 image via debugfs (opened read-only: no -w).
# One line per entry: type path mode uid gid size sha256|target  xattrs=<all ea_list lines>  mtime=<..>
import sys, subprocess, hashlib, re
img = sys.argv[1]
def dfs(cmd):
    return subprocess.run(['debugfs', '-R', cmd, img], capture_output=True).stdout
def ls(d):
    out = dfs('ls -p "%s"' % d).decode(errors='replace')
    ents = []
    for l in out.splitlines():
        p = l.split('/')
        if len(p) < 7: continue
        ino, mode, uid, gid, name = p[1], p[2], p[3], p[4], p[5]
        if name in ('.', '..'): continue
        ents.append((name, int(mode, 8), uid, gid))
    return ents
def xattrs(path):
    out = dfs('ea_list "%s"' % path).decode(errors='replace')
    lines = [l.strip() for l in out.splitlines() if l.strip() and not l.startswith('Extended attributes')]
    return '|'.join(sorted(lines)) or '-'
def stat(path):
    st = dfs('stat "%s"' % path).decode(errors='replace')
    m = re.search(r'mtime: [^-]*-- (.*)', st)
    f = re.search(r'Flags: (0x[0-9a-f]+)', st)
    return st, (m.group(1).strip() if m else '?'), (f.group(1) if f else '?')
def walk(d):
    for name, mode, uid, gid in sorted(ls(d)):
        path = d.rstrip('/') + '/' + name
        t = mode >> 12
        xa = xattrs(path)
        st, mt, fl = stat(path)
        if t == 0o10:
            data = dfs('cat "%s"' % path)
            print('f %s %o %s %s %d %s xa=%s flags=%s\tmtime=%s' % (path, mode & 0o7777, uid, gid, len(data), hashlib.sha256(data).hexdigest(), xa, fl, mt))
        elif t == 0o12:
            m = re.search(r'Fast link dest: "([^"]*)"', st)
            tgt = m.group(1) if m else dfs('cat "%s"' % path).decode(errors='replace')
            print('l %s %o %s %s -> %s xa=%s flags=%s\tmtime=%s' % (path, mode & 0o7777, uid, gid, tgt, xa, fl, mt))
        elif t == 0o4:
            print('d %s %o %s %s xa=%s flags=%s\tmtime=%s' % (path, mode & 0o7777, uid, gid, xa, fl, mt))
            if name != 'lost+found': walk(path)
        else:
            print('? %s %o %s %s xa=%s\tmtime=%s' % (path, mode, uid, gid, xa, mt))
print('d / xa=%s' % xattrs('/'))
walk('/')

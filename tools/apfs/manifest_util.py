"""Helpers for writing mkapfs.py manifests on Windows.

NTFS gives every file mode 100666 and every directory 040777 through os.lstat, so an image built
on Windows has no execute bits unless a manifest sets them -- and XNU's exec_check_permissions
then refuses the program with EACCES. These helpers walk a tree and emit a manifest line for every
path, with the mode a Unix build would have given it.
"""
import os

MACHO_MAGICS = (
    b'\xcf\xfa\xed\xfe',  # MH_MAGIC_64 (little endian)
    b'\xce\xfa\xed\xfe',  # MH_MAGIC
    b'\xfe\xed\xfa\xcf',  # MH_CIGAM_64
    b'\xfe\xed\xfa\xce',  # MH_CIGAM
    b'\xca\xfe\xba\xbe',  # FAT_MAGIC
    b'\xca\xfe\xba\xbf',  # FAT_MAGIC_64
)


def long_path(path):
    if os.name == 'nt' and not path.startswith('\\\\?\\'):
        return '\\\\?\\' + os.path.abspath(path)
    return path


def is_executable_file(path):
    """A Mach-O (thin or fat) or a #! script."""
    try:
        with open(long_path(path), 'rb') as f:
            head = f.read(4)
    except OSError:
        return False
    return head in MACHO_MAGICS or head[:2] == b'#!'


def line(mode, uid, gid, rel, target=None):
    s = '%o\t%d\t%d\t%s' % (mode, uid, gid, rel)
    if target is not None:
        s += '\t' + target
    return s + '\n'


def tree_lines(root, file_mode=None, skip=()):
    """Manifest lines for every directory and regular file under root, parents before children.

    file_mode(rel, full_path) -> (mode, uid, gid) or None for the default:
    100755 for a Mach-O or script, 100644 otherwise. Directories are 040755 root:wheel.
    Paths in skip (and everything under them) are left out.
    """
    out = []
    skip = tuple(s.strip('/') for s in skip)

    def skipped(rel):
        return any(rel == s or rel.startswith(s + '/') for s in skip)

    for dirpath, dirnames, filenames in os.walk(long_path(root)):
        dirnames.sort()
        rel_dir = os.path.relpath(dirpath, long_path(root)).replace(os.sep, '/')
        rel_dir = '' if rel_dir == '.' else rel_dir
        for d in list(dirnames):
            rel = rel_dir + '/' + d if rel_dir else d
            if skipped(rel) or os.path.islink(os.path.join(dirpath, d)):
                dirnames.remove(d)
                continue
            out.append(line(0o40755, 0, 0, rel))
        for fn in sorted(filenames):
            rel = rel_dir + '/' + fn if rel_dir else fn
            full = os.path.join(dirpath, fn)
            if skipped(rel) or os.path.islink(full):
                continue
            m = file_mode(rel, full) if file_mode else None
            if m is None:
                m = (0o100755 if is_executable_file(full) else 0o100644, 0, 0)
            out.append(line(m[0], m[1], m[2], rel))
    return out


def manifest_paths(lines):
    paths = set()
    for l in lines:
        f = l.rstrip('\r\n').split('\t')
        if len(f) >= 4 and f[3]:
            paths.add(f[3])
    return paths

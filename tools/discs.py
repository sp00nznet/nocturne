#!/usr/bin/env python3
"""Install Nocturne from your own two CDs into a folder, without its installer.

The game is in an InstallShield 5 cabinet set on the discs: DATA1.HDR and
DATA1.CAB on disc 1, DATA2.CAB on disc 2. The language (ENGLISH.POD: the
subtitles and their voice database) is in disc 1's _USER1.CAB beside the five
others. This finds those files in what you give it and unpacks a full English
install (1.2 GB) with pcrecomp's tools/assets/isextract.py. The discs' own
SETUP.EXE is never run.

A source is any of:
  - a disc image: .mdf (Alcohol 120%), .iso, .bin or .img; raw 2352- and
    2448-byte sectors are read as well as 2048-byte ones
  - a disc's folder: a drive letter (D:\\), a mounted image, or the disc
    copied to a folder
  - a folder holding any of those (both images side by side, say)

    py -3 tools/discs.py game  D:\\Nocturne\\NOCTURNE_1.mdf D:\\Nocturne\\NOCTURNE_2.mdf
    py -3 tools/discs.py game  E:\\ F:\\
    py -3 tools/discs.py game  "C:\\My discs\\Nocturne"
"""
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PCR = os.environ.get('PCRECOMP', os.path.join(HERE, '..', '..', 'pcrecomp'))
sys.path.insert(0, os.path.join(PCR, 'tools', 'assets'))
import iso_peek      # noqa: E402  ISO9660 directory walk
import isextract     # noqa: E402  InstallShield 5/6 cabinets

WANT = ('DATA1.HDR', 'DATA1.CAB', 'DATA2.CAB', '_USER1.HDR', '_USER1.CAB')
IMAGES = ('.mdf', '.iso', '.bin', '.img')


class Image:
    """An image's 2048-byte user data, whatever its sector size."""

    def __init__(self, path):
        self.fh = open(path, 'rb')
        for stride, skip in ((2048, 0), (2352, 16), (2448, 16), (2352, 24), (2448, 24)):
            self.fh.seek(16 * stride + skip)
            if self.fh.read(6)[1:6] == b'CD001':
                self.stride, self.skip = stride, skip
                return
        raise ValueError('not a CD image: %s' % path)

    def read(self, off, size):
        out = bytearray()
        while size > 0:
            lba, at = divmod(off, 2048)
            n = min(size, 2048 - at)
            self.fh.seek(lba * self.stride + self.skip + at)
            out += self.fh.read(n)
            off, size = off + n, size - n
        return bytes(out)


def candidates(src):
    if os.path.isdir(src):
        top = [os.path.join(src, n) for n in os.listdir(src)]
        if any(os.path.basename(p).upper() in WANT for p in top):
            yield 'dir', src
        for p in sorted(top):
            if os.path.splitext(p)[1].lower() in IMAGES:
                yield 'image', p
    elif os.path.splitext(src)[1].lower() in IMAGES:
        yield 'image', src


def copy(kind, v, dest):
    """One file from a disc folder (v: its path) or an image (v: img, off, size, path)."""
    size = os.path.getsize(v) if kind == 'dir' else v[2]
    if os.path.exists(dest) and os.path.getsize(dest) == size:
        print('  %s: already there' % os.path.basename(dest))
        return
    print('  %s (%.0f MB) from %s' % (os.path.basename(dest), size / 1048576.0, v if kind == 'dir' else v[3]))
    with open(dest + '.part', 'wb') as out:
        if kind == 'dir':
            with open(v, 'rb') as f:
                shutil.copyfileobj(f, out, 8 << 20)
        else:
            img, off, size, _ = v
            for k in range(0, size, 8 << 20):
                out.write(img.read(off + k, min(8 << 20, size - k)))
    os.replace(dest + '.part', dest)


def scan(sources, work, done):
    """Copy every wanted file the sources hold now into work/; done collects their names."""
    for src in sources:
        for kind, p in candidates(src):
            if kind == 'dir':
                for n in os.listdir(p):
                    if n.upper() in WANT and n.upper() not in done:
                        copy('dir', os.path.join(p, n), os.path.join(work, n.lower()))
                        done.add(n.upper())
                continue
            try:
                img = Image(p)
            except ValueError as e:
                print('  skipped: %s' % e)
                continue
            for path, off, size in iso_peek.walk(img):
                if path.upper() in WANT and path.upper() not in done:
                    copy('image', (img, off, size, p), os.path.join(work, path.lower()))
                    done.add(path.upper())


def gather(sources, work):
    """Copy the cabinets (WANT) from the sources into work/. With one drive
    the discs take turns: what disc 1 holds is copied, then disc 2 is asked for."""
    os.makedirs(work, exist_ok=True)
    done = set()
    while True:
        scan(sources, work, done)
        missing = [n for n in WANT if n not in done]
        if not missing:
            return [os.path.join(work, n.lower()) for n in WANT]
        disc = 2 if missing == ['DATA2.CAB'] else 1
        if not sys.stdin.isatty() or not any(os.path.isdir(s) for s in sources):
            sys.exit('not found: %s (disc 1 has DATA1.HDR, DATA1.CAB and the _USER1 pair, disc 2 DATA2.CAB)'
                     % ', '.join(missing))
        input('  Put disc %d in the drive and press Enter: ' % disc)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    out, sources = sys.argv[1], sys.argv[2:]
    work = os.path.join(os.path.dirname(HERE), 'work', 'discs')
    hdr, cab, _, uhdr, ucab = gather(sources, work)
    print('  unpacking the cabinets into %s' % out)
    isextract.ISCabinet(hdr, cab).extract_all(out, include_loose=False)
    langs = os.path.join(work, 'languages')
    isextract.ISCabinet(uhdr, ucab).extract_all(langs, include_loose=False)
    shutil.copyfile(os.path.join(langs, 'ENGLISH.POD'), os.path.join(out, 'ENGLISH.POD'))
    exe = os.path.join(out, 'nocturne.exe')
    if not os.path.exists(exe):
        sys.exit('the cabinets held no nocturne.exe')
    print('  done: %s' % exe)
    return 0


if __name__ == '__main__':
    sys.exit(main())

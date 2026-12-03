#!/usr/bin/env python3
"""compare.py <core.so> <frames> <game>...: runs each game in atrrun and in a reference libretro
core and compares their pictures at the end of the run. The two emulators' palettes and crops
differ, so a frame matches when one colour of ours always lands on one colour of theirs, at the
best vertical shift, against the nearest of a few of the reference's frames. Prints one line per
game: the share of pixels that match, the shift, and the frame offset.

Environment: ATRRUN, RETRORUN, ATRARGS, RETROARGS, INPUT (atrrun's script), RETROINPUT (retrorun's),
JOBS, KEEP (a folder to leave the worst frames' pictures in)."""
import os, subprocess, sys, tempfile, shutil
import numpy as np
from concurrent.futures import ThreadPoolExecutor

here = os.path.dirname(os.path.abspath(__file__))
atrrun = os.environ.get('ATRRUN', os.path.join(here, '..', 'build', 'atrrun'))
retrorun = os.environ.get('RETRORUN', os.path.join(here, '..', 'build', 'retrorun'))
keep = os.environ.get('KEEP')

def load(path):
    data = open(path, 'rb').read()
    parts = data.split(b'\n', 3)
    w, h = map(int, parts[1].split())
    a = np.frombuffer(parts[3], dtype=np.uint8).reshape(h, w, 3).astype(np.uint32)
    return a[:, :, 0] << 16 | a[:, :, 1] << 8 | a[:, :, 2]

def score(ours, theirs):
    """The best share of matching pixels over vertical shifts, and the shift."""
    if theirs.shape == ours.shape[::-1] and theirs.shape[0] != theirs.shape[1]:
        # The reference turned the picture for a game played sideways: try both ways
        a = score(ours, np.rot90(theirs, 1))
        b = score(ours, np.rot90(theirs, -1))
        return max(a, b)
    if theirs.shape[1] != ours.shape[1]:
        # Doubled or halved width
        if theirs.shape[1] == ours.shape[1] * 2:
            theirs = theirs[:, ::2]
        elif ours.shape[1] == theirs.shape[1] * 2:
            ours = ours[:, ::2]
        else:
            # A wider or narrower crop: line the two up by their outlines (where a pixel differs
            # from the one to its left or above, whatever the palettes), then score the best few
            return cropped(ours, theirs)
    return shifted(ours, theirs)

def outline(a):
    e = np.zeros(a.shape, dtype=bool)
    e[:, 1:] |= a[:, 1:] != a[:, :-1]
    e[1:, :] |= a[1:, :] != a[:-1, :]
    return e

def cropped(ours, theirs):
    eo, et = outline(ours), outline(theirs)
    h, w = min(ours.shape[0], theirs.shape[0]), min(ours.shape[1], theirs.shape[1])
    rx = abs(ours.shape[1] - theirs.shape[1]) + 8
    ry = abs(ours.shape[0] - theirs.shape[0]) + 24
    tries = []
    for dx in range(-rx, rx + 1):
        for dy in range(-ry, ry + 1):
            ax, bx, ay, by = max(0, dx), max(0, -dx), max(0, dy), max(0, -dy)
            n = min(ours.shape[1] - ax, theirs.shape[1] - bx)
            m = min(ours.shape[0] - ay, theirs.shape[0] - by)
            if n < w * 3 // 4 or m < h * 3 // 4:
                continue
            tries.append(((eo[ay:ay + m, ax:ax + n] & et[by:by + m, bx:bx + n]).sum(), dx, dy))
    tries.sort(reverse=True)
    best = (0.0, 0)
    for _, dx, dy in tries[:4]:
        ax, bx, ay, by = max(0, dx), max(0, -dx), max(0, dy), max(0, -dy)
        n = min(ours.shape[1] - ax, theirs.shape[1] - bx)
        m = min(ours.shape[0] - ay, theirs.shape[0] - by)
        s, _ = shifted(ours[ay:ay + m, ax:ax + n], theirs[by:by + m, bx:bx + n], 0)
        if s > best[0]:
            best = (s, dy)
    return best

def shifted(ours, theirs, reach=None):
    best = (0.0, 0)
    if reach is None:
        reach = min(48, min(ours.shape[0], theirs.shape[0]) // 4)
    for dy in range(-reach, reach + 1):
        a0, b0 = max(0, dy), max(0, -dy)
        n = min(ours.shape[0] - a0, theirs.shape[0] - b0)
        if n < min(ours.shape[0], theirs.shape[0]) * 3 // 4:
            continue
        a = ours[a0:a0 + n].ravel().astype(np.uint64)
        b = theirs[b0:b0 + n].ravel().astype(np.uint64)
        pairs, counts = np.unique(a << 32 | b, return_counts=True)
        # For each colour of ours, the commonest colour of theirs counts as its match
        mine = pairs >> 32
        matched = 0
        for colour in np.unique(mine):
            matched += counts[mine == colour].max()
        # A blank picture matches anything; count it only against a blank one
        s = matched / a.size
        if len(np.unique(a)) == 1 and len(np.unique(b)) > 1:
            s = 0.0
        # Prefer no shift when shifts tie
        if s > best[0] + 1e-9:
            best = (s, dy)
    return best

def run(game):
    tmp = tempfile.mkdtemp(dir='/dev/shm')
    try:
        a = [atrrun, *os.environ.get('ATRARGS', '').split(), '--ppm-range', str(frames), str(frames), tmp + '/a']
        if os.environ.get('INPUT'):
            a += ['--input', os.environ['INPUT']]
        b = [retrorun, core, game, str(frames + 3), '--ppm-range', str(frames - 3), str(frames + 3), tmp + '/b',
             *os.environ.get('RETROARGS', '').split()]
        if os.environ.get('RETROINPUT'):
            b += ['--input', os.environ['RETROINPUT']]
        subprocess.run(a + [game, str(frames)], capture_output=True, timeout=300)
        rb = subprocess.run(b, capture_output=True, timeout=300)
        if os.environ.get("DEBUG"):
            print(b, rb.returncode, rb.stdout, rb.stderr[-300:])
        ours = tmp + f'/a{frames:05d}.ppm'
        if not os.path.exists(ours):
            return (0.0, 0, 0, game, 'no picture of ours')
        ours_a = load(ours)
        best = (0.0, 0, 0)
        best_path = None
        for off in range(-3, 4):
            path = tmp + f'/b{frames + off:05d}.ppm'
            if not os.path.exists(path):
                continue
            s, dy = score(ours_a, load(path))
            if best_path is None or s > best[0]:
                best, best_path = (s, dy, off), path
        if best_path is None:
            return (0.0, 0, 0, game, 'no picture of theirs')
        if keep and best[0] < float(os.environ.get('KEEP_BELOW', '0.995')):
            name = os.path.basename(game).replace(' ', '_')
            shutil.copy(ours, os.path.join(keep, name + '.ours.ppm'))
            shutil.copy(best_path, os.path.join(keep, name + '.theirs.ppm'))
        return (*best, game, '')
    except Exception as e:
        return (0.0, 0, 0, game, repr(e)[:80])
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

if __name__ == '__main__':
    core, frames, games = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    with ThreadPoolExecutor(int(os.environ.get('JOBS', 8))) as pool:
        for s, dy, off, game, note in pool.map(run, games):
            print(f'{s:.4f}\t{dy}\t{off}\t{game}\t{note}', flush=True)

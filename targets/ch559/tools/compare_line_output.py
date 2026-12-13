#!/usr/bin/env python3
"""compare_line_output.py <old.json> <new.json> -- are two builds' renderers drawing the same lines?

Reads two runs of tools/line_capture.py. A FIELD IMAGE is every picture line a field drew, in line
order; consecutive fields that drew the same image are one image (the picture holds still between
poses, and the two runs need not hold each pose for the same number of fields). The two runs' images
are then compared in order, byte for byte, and the first difference is shown. Only complete fields
are compared (the first field is skipped: it starts before the program's first picture). The two
sequences may start one or two images apart (a program that builds its first picture before the
stream starts shows it a field earlier); the alignment with the most images in common is used and
said.

    --from-image K             start comparing at the K-th image of each run (after the alignment):
                               for a first picture the old build is known to draw wrongly
    --except-rows FIRST-LAST   compare those picture rows separately: report how many of their lines
                               differ instead of stopping (for rows whose content is meant to differ,
                               such as an instrument that reads the program's own stack depth)
"""
import json
import sys


def images(path):
    run = json.load(open(path))
    by_field = {}
    for capture in run["captures"]:
        by_field.setdefault(capture["field"], {})[capture["line"]] = capture["bytes"]
    fields = sorted(by_field)
    lines = max(len(by_field[f]) for f in fields)
    complete = [f for f in fields[1:] if len(by_field[f]) == lines]
    sequence = []
    for field in complete:
        image = tuple(by_field[field][line] for line in sorted(by_field[field]))
        if not sequence or sequence[-1][1] != image:
            sequence.append((field, image))
    return sequence, run


ALIGNMENT_SEARCH = 3          # images either way: more than any start-up difference seen


def lines_differing(a, b, excepted):
    return sum(1 for row, (x, y) in enumerate(zip(a, b)) if x != y and row not in excepted)


def main():
    excepted = set()
    if "--except-rows" in sys.argv:
        first, last = map(int, sys.argv[sys.argv.index("--except-rows") + 1].split("-"))
        excepted = set(range(first, last + 1))
    old, old_run = images(sys.argv[1])
    new, new_run = images(sys.argv[2])
    new_images = [image for _, image in new]

    def agreement(k):
        pairs = [(image, new_images[i + k]) for i, (_, image) in enumerate(old) if 0 <= i + k < len(new)]
        return (len(pairs) > 0, -sum(lines_differing(a, b, excepted) for a, b in pairs) / max(len(pairs), 1))
    shift = max(range(-ALIGNMENT_SEARCH, ALIGNMENT_SEARCH + 1), key=agreement)
    if shift > 0:
        new = new[shift:]
    elif shift < 0:
        old = old[-shift:]
    print(f"aligned with the new run {shift:+d} images from the old")
    if "--from-image" in sys.argv:
        skip = int(sys.argv[sys.argv.index("--from-image") + 1])
        old, new = old[skip:], new[skip:]
        print(f"comparing from image {skip}")
    count = min(len(old), len(new))
    excepted_differing = 0
    for index in range(count):
        (old_field, old_image), (new_field, new_image) = old[index], new[index]
        excepted_differing += sum(1 for row in excepted if old_image[row] != new_image[row])
        if lines_differing(old_image, new_image, excepted):
            for line, (a, b) in enumerate(zip(old_image, new_image)):
                if a != b and line not in excepted:
                    first = next(i for i in range(0, len(a), 2) if a[i:i + 2] != b[i:i + 2]) // 2
                    sys.exit(f"DIFFERENT: image {index} (old field {old_field}, new field {new_field}), "
                             f"line {line}, first at byte {first}:\n  old {a}\n  new {b}")
    lines = sum(len(image) - len(excepted) for _, image in old[:count])
    print(f"IDENTICAL: {count} field images ({lines} lines) byte for byte "
          f"(old run {len(old)} images, new run {len(new)})")
    if excepted:
        print(f"  rows {min(excepted)}-{max(excepted)} compared apart: {excepted_differing} of "
              f"{count * len(excepted)} lines differ")


if __name__ == "__main__":
    main()

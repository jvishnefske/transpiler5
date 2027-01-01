#!/usr/bin/env python3
"""Checks that sonar-project.properties indexes every file under test/ once.

test/ is listed in both sonar.sources and sonar.tests: its C and C++ files
are analysed as main code (the CFamily analyzer disregards sonar.tests) and
everything else as test code. sonar.exclusions and sonar.test.exclusions
split the directory between the two sets. A file that both sets keep stops
the SonarCloud scan ("can't be indexed twice"), and a file that neither
keeps goes unanalysed, which is the bypass this split exists to avoid, and
so does a C or C++ file in the test set. This
check runs in the CI Lint job, so a new kind of file under test/ fails here
first.

It takes no arguments: the repository is the one holding this script.
Exit status 0 when every file is in exactly one set, 1 otherwise.
"""

import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROPERTIES = "sonar-project.properties"
SPLIT_ROOT = "test"
# File types the CFamily analyzer reads. It disregards sonar.tests, so a file
# of these types in the test set would get no analysis.
CFAMILY_SUFFIXES = (".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx")


def read_properties(text):
    """The key/value pairs of a .properties text, continuation lines joined."""
    props = {}
    logical = ""
    for raw in text.splitlines():
        line = raw.strip()
        if not logical and (not line or line.startswith(("#", "!"))):
            continue
        if line.endswith("\\"):
            logical += line[:-1]
            continue
        logical += line
        key, _, value = logical.partition("=")
        props[key.strip()] = value.strip()
        logical = ""
    return props


def split_list(value):
    """A comma-separated property value as a list of its non-empty entries."""
    return [item.strip() for item in value.split(",") if item.strip()]


def glob_to_regex(pattern):
    """A compiled regex for a Sonar path pattern (**, * and ?)."""
    out = []
    i = 0
    while i < len(pattern):
        if pattern.startswith("**/", i):
            out.append("(?:.*/)?")
            i += 3
        elif pattern.startswith("**", i):
            out.append(".*")
            i += 2
        elif pattern[i] == "*":
            out.append("[^/]*")
            i += 1
        elif pattern[i] == "?":
            out.append("[^/]")
            i += 1
        else:
            out.append(re.escape(pattern[i]))
            i += 1
    return re.compile("".join(out) + r"\Z")


def under(path, roots):
    """Whether path is one of roots or inside one of them."""
    return any(
        path == root or path.startswith(root.rstrip("/") + "/") for root in roots
    )


def classify(path, props):
    """The sets ("main", "test") that keep path, as a tuple."""
    sets = []
    for name, roots_key, excl_key in (
        ("main", "sonar.sources", "sonar.exclusions"),
        ("test", "sonar.tests", "sonar.test.exclusions"),
    ):
        roots = split_list(props.get(roots_key, ""))
        excluded = [glob_to_regex(p) for p in split_list(props.get(excl_key, ""))]
        if under(path, roots) and not any(rx.match(path) for rx in excluded):
            sets.append(name)
    return tuple(sets)


def files_under(repo, root):
    """Every file below repo/root, as a repo-relative path with / separators.

    Python's bytecode caches are left out: they are git-ignored, and the
    scanner does not index git-ignored files.
    """
    found = []
    for dirpath, dirnames, filenames in os.walk(os.path.join(repo, root)):
        dirnames[:] = sorted(d for d in dirnames if d != "__pycache__")
        rel = os.path.relpath(dirpath, repo).replace(os.sep, "/")
        found.extend(
            f"{rel}/{name}" for name in sorted(filenames) if not name.endswith(".pyc")
        )
    return found


def problems(repo):
    """One message per file under test/ that is not in exactly one set."""
    with open(os.path.join(repo, PROPERTIES), encoding="utf-8") as handle:
        props = read_properties(handle.read())
    messages = []
    for path in files_under(repo, SPLIT_ROOT):
        sets = classify(path, props)
        if len(sets) == 2:
            messages.append(f"{path}: indexed as both main and test code")
        elif not sets:
            messages.append(f"{path}: not indexed, so SonarCloud never analyses it")
        elif path.endswith(CFAMILY_SUFFIXES) and sets != ("main",):
            messages.append(
                f"{path}: C/C++ in the test set, which the CFamily analyzer skips"
            )
    return messages


def main():
    found = problems(REPO)
    for message in found:
        print(message, file=sys.stderr)
    if found:
        print(
            f"{len(found)} file(s) under {SPLIT_ROOT}/ break the split in {PROPERTIES}",
            file=sys.stderr,
        )
        return 1
    print(f"every file under {SPLIT_ROOT}/ is indexed exactly once")
    return 0


if __name__ == "__main__":
    sys.exit(main())

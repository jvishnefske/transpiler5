#!/usr/bin/env python3
"""Same tool as scripts/compdb-probe/aggregate.py, which this runs unchanged.

probe/ kept a byte-for-byte copy of the compdb-probe scripts; it now forwards
to the one maintained copy so the two cannot drift."""

import os
import runpy

runpy.run_path(
    os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
        "scripts",
        "compdb-probe",
        "aggregate.py",
    ),
    run_name="__main__",
)

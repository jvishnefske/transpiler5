"""The scratch tree the paper-data drivers read and write.

The v3 measurements were run from an agent session whose scratchpad lived in
a per-session directory under the shared temporary directory.  A fixed,
predictable name in a world-writable directory is a hazard (another user can
create it first, or swap in a symlink), and the session directory is long
gone anyway, so the drivers now share one location that the person running
them owns: ``$PAPER_SCRATCH`` when set, otherwise ``build/paper-scratch`` in
this checkout (``build`` is already ignored as build output).  Point
``PAPER_SCRATCH`` at a copy of the old scratchpad to re-run a comparison
against it.
"""

import os
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SCRATCH = Path(os.environ.get("PAPER_SCRATCH") or REPO / "build" / "paper-scratch")

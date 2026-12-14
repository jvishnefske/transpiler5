"""Where the docs/pmf spike scripts find the scratch trees they measured.

The spikes ran out of fixed directories under the shared temporary directory
(``fr277`` for the pinned woff2/brunsli/brotli checkouts of
frontier/modules.toml, ``enumspk``, ``hc``, ``hyb``, and the ``wt-hc-spike``
worktree).  A fixed name in a world-writable directory can be created or
symlinked by another user first, so the scripts now resolve those trees under
one root that the person re-running them owns: ``$PMF_SPIKE_ROOT`` when set,
otherwise ``build/pmf-spikes`` in this checkout.  The tree names below it are
unchanged, so copying (or linking) an archived scratch tree into that root
reproduces the original layout.
"""

import os
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SPIKE_ROOT = Path(os.environ.get("PMF_SPIKE_ROOT") or REPO / "build" / "pmf-spikes")
FR277 = SPIKE_ROOT / "fr277"
FSRC = FR277 / "fsrc"
FRONT_HEAD = FR277 / "front-head"
HC_WORKTREE = SPIKE_ROOT / "wt-hc-spike"

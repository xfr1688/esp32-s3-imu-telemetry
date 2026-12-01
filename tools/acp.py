#!/usr/bin/env python3
"""能力包薄入口：python tools/acp.py <command> [options]"""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from acp.cli import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main())
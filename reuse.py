#!/usr/bin/env python3
"""Entry point. Run `python reuse.py --help`; see AGENTS.md for the workflow."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "tools"))

from reuse.cli import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main())

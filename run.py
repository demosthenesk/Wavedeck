#!/usr/bin/env python3
"""Launcher that works from the source folder or an installed copy."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from wavedeck.app import main  # noqa: E402

sys.exit(main())

"""MorphOpt desktop workspaces for task definition, optimization and FEA.

The editor writes native .morph tasks. The observer starts the C++ executable
and follows its result archive. The FEA workspace reanalyzes a private copy of
a completed iteration with TorchFEA.
"""

from __future__ import annotations


def run_app() -> int:
    """Launch the MorphOpt UI (creates the QApplication and enters the loop).

    Returns:
        int: Qt event loop exit status.
    """
    from .app import main

    return main()


__all__ = ["run_app"]

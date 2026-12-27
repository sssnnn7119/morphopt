"""Command-line entry point for the native desktop application."""

from typing import NoReturn

from ..cli import main, open_ui


def run_app() -> NoReturn:
    """Launch the native desktop with command-line task or result arguments."""
    main(desktop=True)


__all__ = ["open_ui", "run_app"]

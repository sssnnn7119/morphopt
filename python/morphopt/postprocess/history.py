"""Read the rows committed by the optimization process."""

from __future__ import annotations

import csv
import json
from dataclasses import dataclass, field
from itertools import islice
from pathlib import Path
from typing import Any


@dataclass
class History:
    """Recorded iterations with the kernel's nested metric and optimizer fields."""

    records: list[dict[str, Any]] = field(default_factory=list)

    @property
    def iteration(self) -> int:
        """Return the number of committed iterations."""
        return len(self.records)

    @classmethod
    def read(cls, folder: Path, iteration: int | None = None) -> History:
        """Read a committed prefix without loading any meshes or task code.

        Args:
            folder: Optimization log directory.
            iteration: Last row to include. None selects all completed iterations.

        Returns:
            History: Decoded records in solver order.
        """
        path = folder / "history_record.csv"
        if not path.is_file():
            return cls()
        with path.open(encoding="utf-8", newline="") as stream:
            rows = islice(csv.DictReader(stream), iteration)
            return cls(
                [
                    {key: json.loads(value) for key, value in row.items() if value}
                    for row in rows
                ]
            )

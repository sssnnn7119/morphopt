"""Application services shared by the MorphOpt desktop views.

The package is deliberately independent from Qt widgets.  It coordinates the
domain model, generated source, result folders and optimization processes;
widgets are responsible only for interaction and presentation.
"""

from .definitions import ProblemLibrary, ProblemSession
from .editing import DefinitionCommands
from .editor_routing import EditorKind, EditorRoute, route_editor
from .expressions import DefinitionValues
from .finite_element import FiniteElementSession
from .quickstart import QuickstartObjective, QuickstartOptions, build_quickstart
from .results import ResultSession
from .runs import (
    OptimizationRunSession,
    RunMode,
    RunSource,
    RunSourceKind,
)

__all__ = [
    "DefinitionCommands",
    "DefinitionValues",
    "EditorKind",
    "EditorRoute",
    "FiniteElementSession",
    "OptimizationRunSession",
    "ProblemLibrary",
    "ProblemSession",
    "QuickstartObjective",
    "QuickstartOptions",
    "ResultSession",
    "RunMode",
    "RunSource",
    "RunSourceKind",
    "build_quickstart",
    "route_editor",
]

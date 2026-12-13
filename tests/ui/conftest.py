"""Keep text assertions independent of the application's default locale."""

import os

import pytest

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import QCoreApplication, QEvent
from PySide6.QtWidgets import QApplication
from shiboken6 import ownedByPython

from morphopt.ui.i18n import localization, set_locale


@pytest.fixture(scope="session", autouse=True)
def ui_test_locale():
    previous = localization.locale
    set_locale("en-US")
    yield
    set_locale(previous)


@pytest.fixture(autouse=True)
def dispose_deferred_widgets():
    """Destroy each test's windows before PySide tears down their child widgets."""
    app = QApplication.instance()
    existing = set(app.topLevelWidgets()) if app is not None else set()
    yield
    app = QApplication.instance()
    if app is not None:
        for widget in app.topLevelWidgets():
            if widget not in existing and widget.parent() is None and ownedByPython(widget):
                widget.deleteLater()
        QCoreApplication.sendPostedEvents(None, QEvent.Type.DeferredDelete)
        app.processEvents()

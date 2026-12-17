# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the packaged launcher with a simulated Kodi dialog and no filesystem scan."""

import json
import runpy
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch


class Item:
    def __init__(self, label, label2):
        self.name = label
        self.title_id = label2

    def setArt(self, value):
        self.art = value


class Dialog:
    def select(self, heading, labels, useDetails):
        assert useDetails
        assert [(item.name, item.title_id) for item in labels] == [
            ("AAA", "CUSA12345"), ("B", "CUSA11111"), ("Z", "CUSA22222")
        ]
        assert labels[0].art["thumb"] == "/user/appmeta/CUSA12345/icon0.png"
        assert labels[1].art["thumb"] == "DefaultAddonGame.png"
        assert labels[2].art["icon"] == "/user/appmeta/CUSA22222/icon0.png"
        return 2


def test_launcher(directory):
    installed = [
        {"name": "Z", "title_id": "CUSA22222", "icon": True},
        {"name": "B", "title_id": "CUSA11111"},
        {"name": "XYZ", "title_id": "CUSA12345", "icon": True},
        {"name": "Kodi", "title_id": "FGNM00012", "icon": True},
        {"name": "Invalid", "title_id": "../BAD/XX", "icon": True},
    ]
    overrides = [{"name": "AAA", "title_id": "cusa12345"}]
    (directory / "ps4-installed-apps.json").write_text(json.dumps(installed), encoding="utf-8")
    (directory / "ps4-apps.json").write_text(json.dumps(overrides), encoding="utf-8")
    commands = []
    modules = {
        "xbmcvfs": SimpleNamespace(translatePath=lambda p: directory / Path(p).name),
        "xbmcgui": SimpleNamespace(ListItem=Item, Dialog=Dialog),
        "xbmc": SimpleNamespace(executebuiltin=commands.append, log=lambda *args: None, LOGINFO=0),
        "xbmcaddon": SimpleNamespace(Addon=lambda: SimpleNamespace(getAddonInfo=lambda _: "PS4")),
    }
    with patch.dict(sys.modules, modules):
        script = runpy.run_path("port/addons/script.ps4.launcher/default.py")
        with patch("os.listdir", side_effect=PermissionError()):
            script["main"]()
            with patch.object(Dialog, "select", return_value=-1):
                script["main"]()
    assert commands == ["LaunchPS4App(CUSA22222)"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        test_launcher(Path(temp))
    print("PS4 launcher labels, icon lookup, fallback, launch and cancel passed")

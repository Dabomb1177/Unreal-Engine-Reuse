import json

import pytest


@pytest.fixture
def game(tmp_path):
    folder = tmp_path / "My Game"
    folder.mkdir()
    (folder / "Game.uproject").write_text('{\n    "FileVersion": 3,\n    "Custom": "keep é"\n}\n', encoding="utf-8")
    return folder


@pytest.fixture
def two(cmd, repo):
    """Quests requires Items."""
    for name in ("Items", "Quests"):
        assert cmd("new-plugin", name, "--summary", "Demo.")[0] == 0
    path = repo.plugins_dir / "Quests/reuse.json"
    path.write_text(path.read_text().replace('"requires": []', '"requires": ["Items"]'))


def test_new_plugin_leaves_no_template_tokens(cmd, repo):
    code, out = cmd("new-plugin", "SaveGames", "--summary", "Saves things.")
    assert code == 0
    for file in out["files"]:
        assert "__" not in file and ".tmpl" not in file
        text = (repo.root / file).read_text()
        assert not any(t in text for t in ("__NAME__", "__UPPER__", "__LOWER__", "__SUMMARY__"))
    assert "class SAVEGAMES_API USaveGamesComponent" in \
        (repo.plugins_dir / "SaveGames/Source/SaveGames/Public/SaveGamesComponent.h").read_text()
    assert json.loads(repo.host.read_text())["Plugins"] == [{"Name": "SaveGames", "Enabled": True}]


@pytest.mark.parametrize("name", ["save", "Save Games", "../Evil", "A", "1Save"])
def test_bad_names_create_nothing(cmd, repo, name):
    assert cmd("new-plugin", name, "--summary", "x")[0] == 2
    assert list(repo.plugins_dir.iterdir()) == []


def test_new_plugin_never_overwrites(cmd):
    cmd("new-plugin", "Demo", "--summary", "x")
    assert cmd("new-plugin", "DEMO", "--summary", "x")[0] == 2


def test_unverified_plugins_are_refused_by_default(cmd, two, game):
    before = (game / "Game.uproject").read_bytes()
    code, out = cmd("install", "Quests", "--to", game)
    assert code == 1 and len(out["reasons"]) == 2
    assert not (game / "Plugins").exists() and (game / "Game.uproject").read_bytes() == before


def test_install_brings_requirements_and_keeps_the_project_file(cmd, two, game):
    code, out = cmd("install", "Quests", "--to", game, "--allow-unverified")
    assert code == 0 and out["copied"] == ["Items", "Quests"] and out["unverified"] == ["Items", "Quests"]
    text = (game / "Game.uproject").read_text(encoding="utf-8")
    assert '    "Custom": "keep é"' in text
    assert [p["Name"] for p in json.loads(text)["Plugins"]] == ["Items", "Quests"]
    assert sorted(p.name for p in (game / "Plugins").iterdir()) == ["Items", "Quests"]
    code, out = cmd("install", "Quests", "--to", game, "--allow-unverified")
    assert code == 0 and out["copied"] == [] and out["enabled"] == []


def test_update_replaces_clean_copies_but_protects_edits(cmd, two, game, repo):
    install = ("install", "Items", "--to", game, "--allow-unverified")
    cmd(*install)
    (repo.plugins_dir / "Items/README.md").write_text("v2")
    copy = game / "Plugins/Items/README.md"
    assert cmd(*install)[0] == 0 and copy.read_text() == "v2"

    copy.write_text("edited in the game")
    code, out = cmd(*install)
    assert code == 1 and "README.md" in out["reasons"][0] and copy.read_text() == "edited in the game"
    assert cmd(*install, "--overwrite")[0] == 0 and copy.read_text() == "v2"


def test_someone_elses_plugin_with_the_same_name_is_protected(cmd, two, game):
    mine = game / "Plugins/Items/Items.uplugin"
    mine.parent.mkdir(parents=True)
    mine.write_text("{}")
    assert cmd("install", "Items", "--to", game, "--allow-unverified")[0] == 1
    assert mine.read_text() == "{}"

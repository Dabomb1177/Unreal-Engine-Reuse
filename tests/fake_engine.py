"""Stands in for Build.bat and UnrealEditor-Cmd in the tool's own tests."""
import json
import os
import subprocess
import sys
import time
from pathlib import Path

role, args = sys.argv[1], sys.argv[2:]
scenario = json.loads(os.environ["FAKE_SCENARIO"])
with open(os.environ["FAKE_CALLS"], "a") as f:
    f.write(json.dumps([role, *args]) + "\n")

if role == "build":
    print(scenario.get("build_output", "Result: Succeeded"))
    sys.exit(scenario.get("build_exit", 0))

if scenario.get("touch"):
    Path(scenario["touch"]).write_text("changed while testing")
if scenario.get("hang"):
    child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"])
    Path(scenario["hang"]).write_text(str(child.pid))
    time.sleep(60)
print(scenario.get("output", ""))
if scenario.get("tests") is not None:
    report = Path(next(a.split("=", 1)[1] for a in args if a.startswith("-ReportExportPath=")))
    report.mkdir(parents=True)
    (report / "index.json").write_text(json.dumps({"tests": scenario["tests"]}), encoding="utf-8-sig")
sys.exit(scenario.get("exit", 0))

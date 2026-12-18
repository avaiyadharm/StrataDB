"""Run the real Studio demo in a private headless Chrome profile."""
import os
from pathlib import Path
import select
import shutil
import signal
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CHECK = """
(async () => {
  const wait = async selector => {
    for (let attempt = 0; attempt < 200; attempt++) {
      const node = document.querySelector(selector);
      if (node) return node;
      await new Promise(resolve => setTimeout(resolve, 20));
    }
    throw Error(selector);
  };
  document.querySelector('[data-view="query"]').click();
  document.querySelector("#sql").value = "SELECT * FROM inventory WHERE id = 2";
  document.querySelector('[value="query"]').click();
  const result = await wait("#results tbody");
  if (!result.textContent.includes("Monitor")) throw Error("wrong SQL result");
  document.querySelector('[value="analyze"]').click();
  const operator = await wait(".operator-flow li:last-child button");
  operator.click();
  if (!document.querySelector(".operator-details").textContent.includes("project")) throw Error("wrong step");
  document.querySelector('[data-view="catalog"]').click();
  (await wait("#tables button")).click();
  await wait("#schema table");
  document.querySelector('[data-view="engine"]').click();
  const tile = await wait(".engine-grid button");
  tile.click();
  if (!document.querySelector(".engine-detail").textContent.includes("metadata")) throw Error("wrong page");
  document.documentElement.dataset.browserResult = "passed";
})().catch(error => document.documentElement.dataset.browserResult = error.message);
"""


def main(server):
    chrome = os.getenv("CHROME") or shutil.which("google-chrome") or shutil.which("chromium") or (
        "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome")
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        studio = shutil.copytree(ROOT / "studio", root / "studio", ignore=shutil.ignore_patterns("__pycache__"))
        with (studio / "static/studio.js").open("a") as script:
            script.write(CHECK)
        demo = subprocess.Popen([sys.executable, str(studio / "demo.py"), "--server", server, "--port", "0"],
                                env={**os.environ, "PYTHONPATH": str(ROOT / "sdk/python/src")},
                                stdout=subprocess.PIPE, text=True)
        try:
            assert select.select([demo.stdout], [], [], 12)[0]
            origin = demo.stdout.readline().strip()
            assert origin.startswith("http://127.0.0.1:")
            result = subprocess.run([chrome, "--headless", "--disable-background-networking", "--no-first-run",
                                     f"--user-data-dir={root / 'profile'}", "--virtual-time-budget=12000",
                                     "--dump-dom", origin], capture_output=True, text=True, timeout=35)
            assert 'data-browser-result="passed"' in result.stdout, (result.returncode, result.stdout[:350], result.stderr[-500:])
            print("Chrome verified SQL rows, operator selection and catalog inspection")
        finally:
            if demo.poll() is None:
                demo.send_signal(signal.SIGINT)
                demo.wait(timeout=10)


if __name__ == "__main__":
    main(sys.argv[1])

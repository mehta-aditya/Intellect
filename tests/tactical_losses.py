"""Replay positions from Intellect's calibration losses at fixed node budgets."""

import argparse
import json
from pathlib import Path
import queue
import subprocess
import threading
import time


def run(executable, cases, budgets):
    with subprocess.Popen(
        [str(executable.resolve())],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    ) as engine:
        output = queue.Queue()

        def read_output():
            for line in engine.stdout:
                output.put(line.strip())
            output.put(None)

        threading.Thread(target=read_output, daemon=True).start()

        def send(command):
            engine.stdin.write(command + "\n")
            engine.stdin.flush()

        def until(prefix):
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                try:
                    line = output.get(timeout=max(0, deadline - time.monotonic()))
                except queue.Empty:
                    break
                if line is None:
                    raise RuntimeError(f"Engine exited while waiting for {prefix!r}")
                if line.startswith("info string Invalid position"):
                    raise RuntimeError(line)
                yield line
                if line.startswith(prefix):
                    return
            raise RuntimeError(f"Timed out waiting for {prefix!r}")

        try:
            send("uci")
            list(until("uciok"))
            for budget in budgets:
                preferred = repeated = 0
                print(f"{budget:,} nodes")
                for case in cases:
                    send("ucinewgame")
                    send("position fen " + case["fen"])
                    send(f"go nodes {budget}")
                    move = list(until("bestmove "))[-1].split()[1]
                    if move in case["preferred"]:
                        result = "reference move"
                        preferred += 1
                    elif move == case["played"]:
                        result = "repeated loss move"
                        repeated += 1
                    else:
                        result = "different move"
                    print(f"  {case['id']}: {move} ({result})")
                print(f"  {preferred}/{len(cases)} reference moves, {repeated} repeated loss moves")
            send("quit")
            if engine.wait(timeout=5) != 0:
                raise RuntimeError("Engine exited with an error")
        finally:
            if engine.poll() is None:
                engine.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--nodes", type=int, nargs="+", default=[25_000, 150_000])
    args = parser.parse_args()
    if any(budget < 1 for budget in args.nodes):
        parser.error("node budgets must be positive")
    cases = json.loads(Path(__file__).with_suffix(".json").read_text(encoding="utf-8"))
    run(args.executable, cases, args.nodes)

import queue
import subprocess
import sys
import threading
import time
from pathlib import Path


def run(executable):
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
            lines = []
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                try:
                    line = output.get(timeout=max(0, deadline - time.monotonic()))
                except queue.Empty:
                    break
                if line is None:
                    raise AssertionError(f"Engine exited before {prefix!r}: {lines}")
                lines.append(line)
                if line.startswith(prefix):
                    return lines
            raise AssertionError(f"Timed out waiting for {prefix!r}: {lines}")

        try:
            send("uci")
            until("uciok")
            send("position startpos moves e2e4")
            send("go perft 2")
            expected = until("time ")[0]
            assert expected == "600", expected

            send("position fen 4k3/8/8/8/8/8/8/4K3 w - - invalid 1")
            until("info string Invalid position FEN")
            send("position startpos moves d2d4 e2e4")
            until("info string Invalid position move")
            send("go perft 2")
            assert until("time ")[0] == expected

            send("position startpos")
            send("go depth 1")
            baseline = until("bestmove ")
            node_count = int(baseline[-2].split()[-1])
            assert node_count > 1

            send(f"go depth 1 nodes {node_count}")
            capped = until("bestmove ")
            assert capped[-2:] == baseline[-2:], (baseline, capped)
            send("go nodes 0")
            assert until("bestmove ")[-2] == "info nodes 0"

            send("go infinite searchmoves e2e4")
            send("stop")
            assert until("bestmove ")[-1] == "bestmove e2e4"
            send("go ponder depth 1 searchmoves d2d4")
            until("info score")
            send("isready")
            assert not any(line.startswith("bestmove ") for line in until("readyok"))
            send("ponderhit")
            assert until("bestmove ")[-1] == "bestmove d2d4"

            send("quit")
            assert engine.wait(timeout=10) == 0
        finally:
            if engine.poll() is None:
                engine.kill()
    print("UCI regressions passed")


if __name__ == "__main__":
    run(Path(sys.argv[1]))

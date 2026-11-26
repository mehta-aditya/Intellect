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
            options = until("uciok")
            assert "option name Hash type spin default 16 min 1 max 1024" in options
            assert "option name Search Probe type combo default off var off var width var evaluation" in options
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

            send("ucinewgame")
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

            send("go movetime 0 wtime 5000 btime 5000 searchmoves e2e4")
            assert until("bestmove ")[-2:] == ["info nodes 0", "bestmove e2e4"]
            send("go wtime 5000 btime 5000 nodes 0 searchmoves d2d4")
            assert until("bestmove ")[-2:] == ["info nodes 0", "bestmove d2d4"]

            send("position fen 7k/6R1/8/5K2/8/8/8/8 b - - 0 1")
            send("go wtime 5000 btime 5000")
            assert until("bestmove ")[-2:] == ["info nodes 0", "bestmove h8g7"]
            send("go ponder wtime 5000 btime 5000")
            send("isready")
            assert not any(line.startswith("bestmove ") for line in until("readyok"))
            send("ponderhit")
            assert until("bestmove ")[-2:] == ["info nodes 0", "bestmove h8g7"]

            mate_position = "position fen 7k/5K2/6Q1/8/8/8/8/8 w - - 0 1"
            mates = ("g6h6", "g6h5")
            search_mates = "go depth 1 searchmoves " + " ".join(mates)
            send("ucinewgame")
            send(mate_position)
            send(search_mates)
            first_mate = until("bestmove ")[-1].split()[1]
            assert first_mate in mates
            other_mate = next(move for move in mates if move != first_mate)
            send("go depth 1 searchmoves " + other_mate)
            assert until("bestmove ")[-1] == "bestmove " + other_mate
            send(mate_position)
            send(search_mates)
            assert until("bestmove ")[-1] == "bestmove " + other_mate
            send("setoption name Hash value 0")
            until("info string Hash must be")
            send(search_mates)
            assert until("bestmove ")[-1] == "bestmove " + other_mate
            send("setoption name HASH value 32")
            send("isready")
            until("readyok")
            send(search_mates)
            assert until("bestmove ")[-1] == "bestmove " + first_mate

            send("go depth 1 searchmoves " + other_mate)
            assert until("bestmove ")[-1] == "bestmove " + other_mate
            send("ucinewgame")
            send(mate_position)
            send(search_mates)
            assert until("bestmove ")[-1] == "bestmove " + first_mate

            send("position startpos")
            send("go infinite searchmoves e2e4")
            send("setoption name Hash value 16")
            assert until("bestmove ")[-1] == "bestmove e2e4"
            send("isready")
            until("readyok")

            for mode in ("off", "evaluation", "width"):
                send("setoption name Search Probe value " + mode)
                send("ucinewgame")
                send("go nodes 100000")
                lines = until("bestmove ")
                assert lines[-2] == "info nodes 100000", lines
                probes = [line for line in lines if line.startswith("info string search probe ")]
                if mode == "off":
                    assert not probes, lines
                else:
                    assert len(probes) == 2, lines
                    assert probes[1] == "info string search probe verification searched", lines
                    words = probes[0].split()
                    assert words[5] != "none" and 0 < int(words[7]) <= 5000 and 1 <= int(words[9]) <= 4

            send("go nodes 100000 searchmoves e2e4")
            lines = until("bestmove ")
            assert lines[-1] == "bestmove e2e4" and not any("search probe" in line for line in lines)

            send("quit")
            assert engine.wait(timeout=10) == 0
        finally:
            if engine.poll() is None:
                engine.kill()
    print("UCI regressions passed")


if __name__ == "__main__":
    run(Path(sys.argv[1]))

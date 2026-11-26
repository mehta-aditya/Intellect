"""Train Intellect's rank-8 evaluator from outcomes or its own principal variations."""

import argparse
from collections import defaultdict
from concurrent.futures import ProcessPoolExecutor
import json
from pathlib import Path
import random
import subprocess

import chess
import chess.engine


RANK = 8
FEATURES = 2 * 6 * 64
SCALE = 64
MAX_WEIGHT = 255
MAX_CORRECTION = 120
MATERIAL = (105, 308, 335, 540, 992, 0)
TEMPERATURE = 250.0
WHITE_OPENING_MOVES = ("c2c4", "d2d4", "e2e4", "g1f3", "b1c3", "g2g3", "b2b3",
                       "c2c3", "d2d3", "e2e3", "f2f4", "b2b4")
OPENING_MOVES = frozenset(chess.Move.from_uci(text) for text in WHITE_OPENING_MOVES)
OPENING_MOVES |= frozenset(chess.Move(chess.square_mirror(move.from_square), chess.square_mirror(move.to_square))
                           for move in OPENING_MOVES)


def pv_leaf(board, result):
    pv = result.info.get("pv")
    score = result.info.get("score")
    if not pv or pv[0] != result.move or score is None or score.white().is_mate():
        return None
    leaf = board.copy(stack=False)
    for move in pv:
        if not leaf.is_legal(move):
            return None
        leaf.push(move)
    if leaf.is_check() or leaf.is_game_over():
        return None
    return leaf.fen()


def play_batch(engine_path, game_ids, nodes, seed, td=False):
    with chess.engine.SimpleEngine.popen_uci(engine_path) as engine:
        if not engine.id.get("name", "").startswith("Intellect "):
            raise ValueError("Self-play requires an Intellect executable.")
        engine.configure({"Hash": 4})
        limit = chess.engine.Limit(nodes=nodes)
        for game_id in game_ids:
            rng = random.Random(seed + game_id)
            board = chess.Board()
            opening = None
            for ply in range(6):
                if ply == 4:
                    opening = board.epd()
                choices = [move for move in board.legal_moves if move in OPENING_MOVES]
                if not choices:
                    break
                board.push(rng.choice(choices))

            positions = []
            for _ in range(120 if td else 280):
                if board.is_game_over():
                    break
                info = chess.engine.INFO_PV | chess.engine.INFO_SCORE if td else chess.engine.INFO_NONE
                result = engine.play(board, limit, game=game_id, info=info)
                move = result.move
                if td and board.ply() >= 14:
                    positions.append(pv_leaf(board, result))
                elif not td and board.ply() >= 14 and not board.is_check() and not board.is_capture(move):
                    positions.append(board.fen())
                board.push(move)
            if td:
                if any(positions):
                    yield {"game": game_id, "opening": opening or board.root().epd(), "leaves": positions}
                continue
            outcome = board.outcome()
            if outcome is not None and positions:
                sample = rng.sample(positions, min(24, len(positions)))
                yield {"game": game_id, "opening": opening or board.root().epd(),
                       "result": outcome.result(), "positions": sample}


def collect_batch(engine_path, game_ids, nodes, seed, td):
    return list(play_batch(engine_path, game_ids, nodes, seed, td))


def generate(args):
    engine_path = str(args.engine.resolve())
    written = 0
    with args.data.open("x", encoding="utf-8") as output, ProcessPoolExecutor(args.workers) as pool:
        for start in range(0, args.games, args.workers * 20):
            stop = min(start + args.workers * 20, args.games)
            batches = [pool.submit(collect_batch, engine_path, range(start + index, stop, args.workers),
                                   args.nodes, args.seed, args.td)
                       for index in range(min(args.workers, stop - start))]
            for future in batches:
                for game in future.result():
                    output.write(json.dumps(game) + "\n")
                    written += 1
            output.flush()
            kind = "trajectories" if args.td else "finished games"
            print(f"{stop}/{args.games} games attempted, {written} {kind} saved", flush=True)


def encode(board):
    own, opponent = [], []
    material = 0
    for square, piece in board.piece_map().items():
        side = int(piece.color != board.turn)
        piece_type = piece.piece_type - 1
        white_square = square ^ 56  # Intellect indexes a8 as square zero.
        own_square = white_square if board.turn == chess.WHITE else square
        own.append((side * 6 + piece_type) * 64 + own_square)
        opponent.append(((1 - side) * 6 + piece_type) * 64 + (own_square ^ 56))
        material += (1 - 2 * side) * MATERIAL[piece_type]
    own += [FEATURES] * (32 - len(own))
    opponent += [FEATURES] * (32 - len(opponent))
    return [own, opponent], material


def game_examples(games):
    for game in games:
        white_result = {"1-0": 1.0, "1/2-1/2": 0.5, "0-1": 0.0}[game["result"]]
        for fen in game["positions"]:
            board = chess.Board(fen)
            ids, material = encode(board)
            target = white_result if board.turn == chess.WHITE else 1 - white_result
            yield fen, ids, material, target


def split_games(records, seed):
    by_opening = defaultdict(list)
    for game in records:
        by_opening[game.get("opening", game["game"])].append(game)
    groups = list(by_opening.values())
    if len(groups) < 10:
        raise ValueError("Training requires at least ten distinct opening groups.")
    random.Random(seed).shuffle(groups)
    test = groups[::10]
    valid = groups[1::10]
    train = [group for index, group in enumerate(groups) if index % 10 >= 2]
    return tuple([game for group in fold for game in group] for fold in (train, valid, test))


def classic_scores(engine, fens):
    run = subprocess.run([str(engine.resolve()), "--classic-eval-stream"],
                         input="\n".join(fens) + "\n", capture_output=True, text=True)
    header, *rows = run.stdout.splitlines() or [""]
    if run.returncode or header != "INTELLECT_CLASSIC_V1" or len(rows) != len(fens):
        raise RuntimeError(f"Failed to evaluate the Intellect baseline. {run.stderr.strip()}")
    return [int(row) for row in rows]


def pair_correction(ids, weights):
    from torch.nn.functional import embedding

    vectors = embedding(ids, weights, padding_idx=FEATURES)
    pairs = (vectors.sum(2).square() - vectors.square().sum(2)).sum(2) * 0.5
    return (pairs[:, 0] - pairs[:, 1]).clamp(-MAX_CORRECTION, MAX_CORRECTION)


def write_weights(path, weights, hybrid):
    import torch

    header = "INTELLECT_FM8_HYBRID_V1" if hybrid else "INTELLECT_FM8_V2"
    with path.open("w", encoding="ascii", newline="\n") as output:
        output.write(header + "\n")
        output.writelines(" ".join(map(str, row)) + "\n" for row in weights[:FEATURES].to(torch.int16).tolist())


def fit(args):
    import torch
    from torch.nn.functional import binary_cross_entropy_with_logits

    torch.set_num_threads(args.workers)
    torch.manual_seed(args.seed)
    records = [json.loads(line) for line in args.data.read_text(encoding="utf-8").splitlines()]
    if len(records) < 10 or len({game["result"] for game in records}) < 2:
        raise ValueError("Training requires at least ten completed games and more than one outcome.")
    train_games, valid_games, test_games = split_games(records, args.seed)
    seen = {fen.rsplit(" ", 2)[0] for game in train_games for fen in game["positions"]}

    def tensors(games, exclude_overlap=True):
        examples = []
        positions = set()
        for fen, ids, material, target in game_examples(games):
            key = fen.rsplit(" ", 2)[0]
            if not exclude_overlap or key not in seen:
                examples.append((fen, ids, material, target))
                positions.add(key)
        seen.update(positions)
        if not examples:
            raise ValueError("A data split is empty after removing overlap with other splits.")
        fens, ids, material, targets = zip(*examples)
        scores = classic_scores(args.engine, fens) if args.engine else material
        return torch.tensor(ids), torch.tensor(scores, dtype=torch.float32), torch.tensor(targets)

    if args.train_games is not None:
        if args.train_games > len(train_games):
            raise ValueError(f"Only {len(train_games)} games are available in the training split.")
        train_games = train_games[:args.train_games]
    train = tensors(train_games, exclude_overlap=False)
    valid = tensors(valid_games)
    test = tensors(test_games)
    print(f"Games by split {len(train_games)} training, {len(valid_games)} validation, {len(test_games)} test",
          flush=True)
    print(f"Training {len(train[0])}, validation {len(valid[0])}, test {len(test[0])} positions", flush=True)
    weights = torch.nn.Parameter(torch.randn(FEATURES + 1, RANK) * 0.08)
    with torch.no_grad():
        weights[FEATURES].zero_()

    def loss(data, table, integer_score=False):
        ids, base_scores, targets = data
        correction = pair_correction(ids, table)
        scores = base_scores + (correction.trunc() if integer_score else correction)
        return binary_cross_entropy_with_logits(scores / TEMPERATURE, targets)

    with torch.no_grad():
        baseline = binary_cross_entropy_with_logits(test[1] / TEMPERATURE, test[2]).item()
    best_loss = float("inf")
    optimizer = torch.optim.AdamW([weights], lr=0.03, weight_decay=0)
    for epoch in range(1, args.epochs + 1):
        for batch in torch.randperm(len(train[0])).split(1024):
            optimizer.zero_grad()
            objective = loss(tuple(column[batch] for column in train), weights)
            (objective + args.l2 * weights.square().mean()).backward()
            optimizer.step()
        with torch.no_grad():
            weights.clamp_(-MAX_WEIGHT / SCALE, MAX_WEIGHT / SCALE)
            quantized = (weights * SCALE).round()
            val_loss = loss(valid, quantized / SCALE, integer_score=True).item()
            if val_loss < best_loss:
                best_loss = val_loss
                best_weights = quantized
                best_epoch = epoch
        if epoch == 1 or epoch % 5 == 0:
            print(f"Epoch {epoch}/{args.epochs}, validation loss {val_loss:.5f}", flush=True)
        if epoch - best_epoch >= 8:
            break

    with torch.no_grad():
        test_loss = loss(test, best_weights / SCALE, integer_score=True).item()
    write_weights(args.model, best_weights, hybrid=bool(args.engine))
    print(f"Best validation loss {best_loss:.5f} at epoch {best_epoch}")
    print(f"Held-out game loss {test_loss:.5f} (base evaluator {baseline:.5f})")


def td_fold(games, engine, horizon, excluded):
    import torch

    material = {}
    fens = {}
    indices = {}
    sequences = []

    def position(fen):
        if fen is None:
            return None
        key = fen.rsplit(" ", 2)[0]
        if key in excluded:
            return None
        if key not in material:
            board = chess.Board(fen)
            material[key] = tuple(board.pieces_mask(piece, color).bit_count()
                                  for color in chess.COLORS for piece in chess.PIECE_TYPES)
            fens[key] = fen
        return key

    for game in games:
        leaves = [position(fen) for fen in game["leaves"]]
        for start in range(len(leaves) - horizon):
            window = leaves[start:start + horizon + 1]
            if None in window or len(set(window)) == 1:
                continue
            if any(material[key] != material[window[0]] for key in window[1:]):
                continue
            sequences.append([indices.setdefault(key, len(indices)) for key in window])

    if not sequences:
        raise ValueError("A split has no eligible same-material leaf sequences.")
    unique_fens = [fens[key] for key in indices]
    encoded = []
    white_sign = []
    for fen in unique_fens:
        board = chess.Board(fen)
        encoded.append(encode(board)[0])
        white_sign.append(1 if board.turn == chess.WHITE else -1)
    scores = classic_scores(engine, unique_fens)
    excluded.update(material)
    return (torch.tensor(encoded), torch.tensor(scores, dtype=torch.float32),
            torch.tensor(white_sign), torch.tensor(sequences))


def fit_td(args):
    import torch
    from torch.nn.functional import smooth_l1_loss

    torch.set_num_threads(args.workers)
    torch.manual_seed(args.seed)
    records = [json.loads(line) for line in args.data.read_text(encoding="utf-8").splitlines()]
    if not records or any("leaves" not in game for game in records):
        raise ValueError("Use a trajectory file produced by generate-td.")
    games = split_games(records, args.seed)
    excluded = set()
    train, valid, test = (td_fold(fold, args.engine, args.horizon, excluded) for fold in games)
    print(f"Trajectories by split {[len(fold) for fold in games]}", flush=True)
    print(f"Sequences by split {[len(fold[3]) for fold in (train, valid, test)]}", flush=True)

    weights = torch.nn.Parameter(torch.randn(FEATURES + 1, RANK) * 0.12)
    with torch.no_grad():
        weights[FEATURES].zero_()
    target_weights = torch.zeros_like(weights)
    coefficients = [(1 - args.trace) * args.trace**i for i in range(args.horizon - 1)]
    # The last available leaf receives the rest of the finite lambda return.
    coefficients.append(args.trace**(args.horizon - 1))
    trace_weights = torch.tensor(coefficients)

    def value(ids, base_scores, sign, table, quantized=False):
        correction = pair_correction(ids, table)
        if quantized:
            correction = (correction.trunc() * args.scale / 100).trunc()
        else:
            correction = correction * args.scale / 100
        return ((base_scores + correction) * sign / 400).tanh()

    def returns(fold, table=None):
        ids, base_scores, sign, sequences = fold
        if table is None:
            values = (base_scores * sign / 400).tanh()
        else:
            batches = zip(ids.split(4096), base_scores.split(4096), sign.split(4096))
            values = torch.cat([value(*batch, table) for batch in batches])
        return values[sequences[:, 1:]].mv(trace_weights)

    def evaluate(fold, targets, table=None):
        ids, base_scores, sign, sequences = fold
        anchors = sequences[:, 0]
        if table is None:
            predictions = (base_scores[anchors] * sign[anchors] / 400).tanh()
        else:
            predictions = torch.cat([value(ids[ids_batch], base_scores[ids_batch], sign[ids_batch],
                                           table, quantized=True) for ids_batch in anchors.split(4096)])
        return smooth_l1_loss(predictions, targets, beta=0.10).item()

    # Validation and test use the same frozen classic returns for every checkpoint.
    valid_targets, test_targets = returns(valid), returns(test)
    base_test = evaluate(test, test_targets)
    best_loss = float("inf")
    optimizer = torch.optim.Adam([weights], lr=0.015)
    ids, base_scores, sign, sequences = train
    for epoch in range(1, args.epochs + 1):
        with torch.no_grad():
            targets = returns(train, target_weights)
        for batch in torch.randperm(len(sequences)).split(1024):
            anchors = sequences[batch, 0]
            optimizer.zero_grad()
            prediction = value(ids[anchors], base_scores[anchors], sign[anchors], weights)
            loss = smooth_l1_loss(prediction, targets[batch], beta=0.10)
            (loss + args.l2 * weights.square().mean()).backward()
            optimizer.step()
        with torch.no_grad():
            weights.clamp_(-MAX_WEIGHT / SCALE, MAX_WEIGHT / SCALE)
            target_weights.lerp_(weights, 0.20)
            quantized = (weights * SCALE).round()
            valid_loss = evaluate(valid, valid_targets, quantized / SCALE)
            if valid_loss < best_loss:
                best_loss, best_weights, best_epoch = valid_loss, quantized, epoch
        if epoch == 1 or epoch % 5 == 0:
            print(f"Epoch {epoch}/{args.epochs}, validation TD loss {valid_loss:.5f}", flush=True)
        if epoch - best_epoch >= 8:
            break

    with torch.no_grad():
        test_loss = evaluate(test, test_targets, best_weights / SCALE)
    write_weights(args.model, best_weights, hybrid=True)
    print(f"Best validation TD loss {best_loss:.5f} at epoch {best_epoch}")
    print(f"Held-out TD loss {test_loss:.5f} (classic {base_test:.5f}), eval scale {args.scale}%")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for command, td in (("generate", False), ("generate-td", True)):
        generate_args = commands.add_parser(command)
        generate_args.add_argument("engine", type=Path)
        generate_args.add_argument("data", type=Path)
        generate_args.add_argument("--games", type=int, default=600)
        generate_args.add_argument("--nodes", type=int, default=1800 if td else 800)
        generate_args.add_argument("--workers", type=int, default=4)
        generate_args.add_argument("--seed", type=int, default=7718)
        generate_args.set_defaults(run=generate, td=td)
    fit_args = commands.add_parser("fit")
    fit_args.add_argument("data", type=Path)
    fit_args.add_argument("model", type=Path)
    fit_args.add_argument("--engine", type=Path, help="Use this Intellect build's classic evaluation as the fixed base.")
    fit_args.add_argument("--train-games", type=int, help="Limit the training split for a data-size comparison.")
    fit_args.add_argument("--epochs", type=int, default=45)
    fit_args.add_argument("--l2", type=float, default=0.25)
    fit_args.add_argument("--workers", type=int, default=2)
    fit_args.add_argument("--seed", type=int, default=7718)
    fit_args.set_defaults(run=fit)
    td_args = commands.add_parser("fit-td")
    td_args.add_argument("data", type=Path)
    td_args.add_argument("model", type=Path)
    td_args.add_argument("--engine", type=Path, required=True)
    td_args.add_argument("--scale", type=int, default=25)
    td_args.add_argument("--horizon", type=int, default=4)
    td_args.add_argument("--trace", type=float, default=0.65)
    td_args.add_argument("--epochs", type=int, default=30)
    td_args.add_argument("--l2", type=float, default=0.035)
    td_args.add_argument("--workers", type=int, default=2)
    td_args.add_argument("--seed", type=int, default=7718)
    td_args.set_defaults(run=fit_td)
    args = parser.parse_args()
    for key in ("games", "nodes", "workers", "epochs", "train_games", "horizon"):
        if (value := getattr(args, key, None)) is not None and value < 1:
            parser.error(f"--{key.replace('_', '-')} must be positive")
    if hasattr(args, "l2") and args.l2 < 0:
        parser.error("--l2 must be nonnegative")
    if args.command == "fit-td" and (not 1 <= args.scale <= 100 or not 0 <= args.trace <= 1):
        parser.error("--scale must be from 1 to 100 and --trace from 0 to 1")
    args.run(args)


if __name__ == "__main__":
    main()

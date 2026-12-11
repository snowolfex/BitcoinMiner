#!/usr/bin/env python3
"""Bounded Z3 experiment for Bitcoin's exact 80-byte SHA-256d header predicate."""

import argparse
import hashlib
import json
import signal
import sys
import threading
from dataclasses import asdict, dataclass
from typing import Callable, Optional


MAX_NONCE_CANDIDATES = 1 << 20
MAX_TIMEOUT_MS = 30_000
K256 = (
    0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5,
    0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
    0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3,
    0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
    0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC,
    0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
    0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7,
    0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
    0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13,
    0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
    0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3,
    0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
    0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5,
    0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
    0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208,
    0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2,
)
SHA256_INIT = (
    0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
    0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19,
)
MASK32 = 0xFFFFFFFF


@dataclass(frozen=True)
class SolveResult:
    status: str
    nonce: Optional[int] = None
    hash: Optional[str] = None
    reason: Optional[str] = None


def _compress_constant(state, block):
    words = [int.from_bytes(block[i:i + 4], "big") for i in range(0, 64, 4)]
    for i in range(16, 64):
        x, y = words[i - 15], words[i - 2]
        s0 = ((x >> 7) | (x << 25)) ^ ((x >> 18) | (x << 14)) ^ (x >> 3)
        s1 = ((y >> 17) | (y << 15)) ^ ((y >> 19) | (y << 13)) ^ (y >> 10)
        words.append((words[i - 16] + s0 + words[i - 7] + s1) & MASK32)

    a, b, c, d, e, f, g, h = state
    for i in range(64):
        s1 = ((e >> 6) | (e << 26)) ^ ((e >> 11) | (e << 21)) ^ ((e >> 25) | (e << 7))
        choice = (e & f) ^ ((~e) & g)
        t1 = (h + s1 + choice + K256[i] + words[i]) & MASK32
        s0 = ((a >> 2) | (a << 30)) ^ ((a >> 13) | (a << 19)) ^ ((a >> 22) | (a << 10))
        majority = (a & b) ^ (a & c) ^ (b & c)
        t2 = (s0 + majority) & MASK32
        a, b, c, d, e, f, g, h = (
            (t1 + t2) & MASK32, a, b, c, (d + t1) & MASK32, e, f, g
        )
    return tuple((initial + result) & MASK32
                 for initial, result in zip(state, (a, b, c, d, e, f, g, h)))


def _require_z3():
    try:
        import z3
    except ImportError as exc:
        raise RuntimeError(
            "The optional solver needs z3-solver (tested with 4.15.4.0); "
            "install it with: python -m pip install z3-solver==4.15.4.0"
        ) from exc
    return z3


def _bv_add(z3, *values):
    result = values[0]
    for value in values[1:]:
        result = result + value
    return result


def _rotr(z3, value, bits):
    return z3.RotateRight(value, bits)


def _compress_symbolic(z3, state, first_words):
    words = list(first_words)
    for i in range(16, 64):
        x, y = words[i - 15], words[i - 2]
        s0 = _rotr(z3, x, 7) ^ _rotr(z3, x, 18) ^ z3.LShR(x, 3)
        s1 = _rotr(z3, y, 17) ^ _rotr(z3, y, 19) ^ z3.LShR(y, 10)
        words.append(_bv_add(z3, words[i - 16], s0, words[i - 7], s1))

    a, b, c, d, e, f, g, h = state
    for i in range(64):
        s1 = _rotr(z3, e, 6) ^ _rotr(z3, e, 11) ^ _rotr(z3, e, 25)
        choice = (e & f) ^ (~e & g)
        t1 = _bv_add(z3, h, s1, choice, z3.BitVecVal(K256[i], 32, ctx=state[0].ctx))
        t1 = _bv_add(z3, t1, words[i])
        s0 = _rotr(z3, a, 2) ^ _rotr(z3, a, 13) ^ _rotr(z3, a, 22)
        majority = (a & b) ^ (a & c) ^ (b & c)
        t2 = _bv_add(z3, s0, majority)
        a, b, c, d, e, f, g, h = t1 + t2, a, b, c, d + t1, e, f, g
    return [old + new for old, new in zip(state, (a, b, c, d, e, f, g, h))]


def _hash_expression(z3, header, nonce):
    midstate = _compress_constant(SHA256_INIT, header[:64])

    def bv(value):
        return z3.BitVecVal(value, 32, ctx=nonce.ctx)

    tail_words = [
        int.from_bytes(header[i:i + 4], "big")
        for i in range(64, 76, 4)
    ]
    nonce_word = z3.Concat(
        z3.Extract(7, 0, nonce), z3.Extract(15, 8, nonce),
        z3.Extract(23, 16, nonce), z3.Extract(31, 24, nonce),
    )
    first_block_words = [bv(x) for x in tail_words]
    first_block_words.extend((nonce_word, bv(0x80000000)))
    first_block_words.extend(bv(0) for _ in range(10))
    first_block_words.append(bv(0x00000280))
    first_digest_state = _compress_symbolic(
        z3, [bv(x) for x in midstate], first_block_words
    )

    second_block_words = list(first_digest_state)
    second_block_words.append(bv(0x80000000))
    second_block_words.extend(bv(0) for _ in range(6))
    second_block_words.append(bv(0x00000100))
    final_state = _compress_symbolic(z3, [bv(x) for x in SHA256_INIT], second_block_words)

    # Bitcoin compares the digest as a little-endian uint256; the CLI target
    # and result use conventional displayed (big-endian) hex.
    reversed_bytes = []
    for word in reversed(final_state):
        reversed_bytes.append(z3.Extract(7, 0, word))
        reversed_bytes.append(z3.Extract(15, 8, word))
        reversed_bytes.append(z3.Extract(23, 16, word))
        reversed_bytes.append(z3.Extract(31, 24, word))
    return z3.Concat(*reversed_bytes)


def solve(header: bytes, target_hex: str, start_nonce: int, end_nonce: int,
          timeout_ms: int = 1000,
          stop_requested: Optional[Callable[[], bool]] = None) -> SolveResult:
    """Solve exact SHA256d(header with nonce) <= target in an inclusive nonce interval.

    The nonce interval is capped at 2^20 values, Z3's check timeout at 30
    seconds, and Z3 receives a resource limit. Model construction occurs
    outside the check timeout. This is a feasibility experiment, not a claim
    that general Bitcoin targets are practically searchable.
    """
    if not isinstance(header, bytes) or len(header) != 80:
        raise ValueError("header must be exactly 80 serialized Bitcoin-header bytes")
    if not isinstance(target_hex, str) or len(target_hex) != 64:
        raise ValueError("target must be exactly 64 hexadecimal digits in display order")
    if any(character not in "0123456789abcdefABCDEF" for character in target_hex):
        raise ValueError("target must contain only hexadecimal digits")
    try:
        target = int(target_hex, 16)
    except ValueError as exc:
        raise ValueError("target must contain only hexadecimal digits") from exc
    if not (0 <= start_nonce <= end_nonce <= 0xFFFFFFFF):
        raise ValueError("nonce interval must satisfy 0 <= start <= end <= 2^32-1")
    if end_nonce - start_nonce + 1 > MAX_NONCE_CANDIDATES:
        raise ValueError(f"nonce interval may contain at most {MAX_NONCE_CANDIDATES} candidates")
    if not (1 <= timeout_ms <= MAX_TIMEOUT_MS):
        raise ValueError(f"timeout must be between 1 and {MAX_TIMEOUT_MS} milliseconds")
    if stop_requested is not None and stop_requested():
        return SolveResult("cancelled", reason="stop requested before solve")

    z3 = _require_z3()
    ctx = z3.Context()
    solver = z3.Solver(ctx=ctx)
    solver.set(timeout=timeout_ms, rlimit=2_000_000)
    nonce = z3.BitVec("nonce", 32, ctx=ctx)
    symbolic_nonce = nonce if start_nonce != end_nonce else z3.BitVecVal(start_nonce, 32, ctx=ctx)
    hash_value = _hash_expression(z3, header, symbolic_nonce)
    solver.add(z3.UGE(nonce, z3.BitVecVal(start_nonce, 32, ctx=ctx)))
    solver.add(z3.ULE(nonce, z3.BitVecVal(end_nonce, 32, ctx=ctx)))
    if start_nonce == end_nonce:
        hash_value = z3.simplify(hash_value)
    if target != (1 << 256) - 1:
        solver.add(z3.ULE(hash_value, z3.BitVecVal(target, 256, ctx=ctx)))
    if stop_requested is not None and stop_requested():
        return SolveResult("cancelled", reason="stop requested while preparing solver")

    monitor_done = threading.Event()
    cancelled = threading.Event()
    monitor = None
    if stop_requested is not None:
        def watch_stop():
            while not monitor_done.wait(0.02):
                if stop_requested():
                    cancelled.set()
                    ctx.interrupt()
                    return

        monitor = threading.Thread(target=watch_stop, name="sha256d-solver-stop", daemon=True)
        monitor.start()

    try:
        status = solver.check()
    finally:
        monitor_done.set()
        if monitor is not None:
            monitor.join()

    if cancelled.is_set() or (stop_requested is not None and stop_requested()):
        return SolveResult("cancelled", reason="stop requested during solve")
    if status == z3.unsat:
        return SolveResult("unsat", reason="no satisfying nonce in the bounded interval")
    if status != z3.sat:
        return SolveResult("unknown", reason=solver.reason_unknown())

    model = solver.model()
    found_nonce = model.eval(nonce, model_completion=True).as_long()
    candidate_header = bytearray(header)
    candidate_header[76:80] = found_nonce.to_bytes(4, "little")
    verified_hash = hashlib.sha256(
        hashlib.sha256(candidate_header).digest()
    ).digest()[::-1].hex()
    if int(verified_hash, 16) > target:
        return SolveResult("error", reason="independent SHA256d verification failed")
    return SolveResult("sat", found_nonce, verified_hash)


def _parse_nonce(value):
    try:
        return int(value, 0)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("nonce must be decimal or 0x-prefixed hexadecimal") from exc


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--header", required=True, help="80-byte serialized header as 160 hex digits")
    parser.add_argument("--target", required=True, help="exact 256-bit target as 64 display-order hex digits")
    parser.add_argument("--start", required=True, type=_parse_nonce, help="inclusive nonce bound")
    parser.add_argument("--end", required=True, type=_parse_nonce, help="inclusive nonce bound")
    parser.add_argument("--timeout-ms", type=int, default=1000)
    args = parser.parse_args(argv)
    try:
        if len(args.header) != 160:
            raise ValueError("header must contain exactly 160 hexadecimal digits")
        header = bytes.fromhex(args.header)
        stop = threading.Event()
        for sig in (signal.SIGINT, getattr(signal, "SIGTERM", signal.SIGINT)):
            try:
                signal.signal(sig, lambda _signum, _frame: stop.set())
            except (ValueError, OSError):
                pass
        result = solve(header, args.target, args.start, args.end, args.timeout_ms, stop.is_set)
    except (ValueError, RuntimeError) as exc:
        print(json.dumps({"status": "error", "reason": str(exc)}))
        return 2
    print(json.dumps(asdict(result), sort_keys=True))
    return 0 if result.status in ("sat", "unsat", "unknown", "cancelled") else 1


if __name__ == "__main__":
    sys.exit(main())

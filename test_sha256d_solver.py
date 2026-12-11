import hashlib
import unittest

from sha256d_solver import MAX_NONCE_CANDIDATES, SolveResult, _hash_expression, solve


GENESIS_NONCE = 2_083_236_893
GENESIS_HASH = "000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f"


def genesis_header():
    merkle_root = bytes.fromhex(
        "4a5e1e4baab89f3a32518a88c31bc87f618f76673e2cc77ab2127b7afdeda33b"
    )
    return (
        (1).to_bytes(4, "little")
        + bytes(32)
        + merkle_root[::-1]
        + (1_231_006_505).to_bytes(4, "little")
        + (0x1D00FFFF).to_bytes(4, "little")
        + bytes(4)
    )


def block_125552_header():
    previous_hash = bytes.fromhex(
        "00000000000008a3a41b85b8b29ad444def299fee21793cd8b9e567eab02cd81"
    )
    merkle_root = bytes.fromhex(
        "2b12fcf1b09288fcaff797d71e950e71ae42b91e8bdb2304758dfcffc2b620e3"
    )
    return (
        (1).to_bytes(4, "little")
        + previous_hash[::-1]
        + merkle_root[::-1]
        + (1_305_998_791).to_bytes(4, "little")
        + (0x1A44B9F2).to_bytes(4, "little")
        + bytes(4)
    )


class Sha256dSolverTests(unittest.TestCase):
    def test_known_genesis_solution_at_exact_hash_target(self):
        header = genesis_header()
        result = solve(header, GENESIS_HASH, GENESIS_NONCE, GENESIS_NONCE, timeout_ms=5000)
        self.assertEqual(result.status, "sat")
        self.assertEqual(result.nonce, GENESIS_NONCE)
        self.assertEqual(result.hash, GENESIS_HASH)

    def test_second_known_mainnet_header(self):
        nonce = 2_504_433_986
        expected = "00000000000000001e8d6829a8a21adc5d38d0a473b144b6765798e61f98bd1d"
        result = solve(block_125552_header(), expected, nonce, nonce, timeout_ms=5000)
        self.assertEqual(result.status, "sat")
        self.assertEqual(result.hash, expected)

    def test_known_genesis_nonce_is_unsatisfiable_below_its_hash(self):
        below_hash = format(int(GENESIS_HASH, 16) - 1, "064x")
        result = solve(genesis_header(), below_hash, GENESIS_NONCE, GENESIS_NONCE, timeout_ms=5000)
        self.assertEqual(result, SolveResult(
            "unsat", reason="no satisfying nonce in the bounded interval"
        ))

    def test_symbolic_search_returns_independently_verified_nonce(self):
        header = genesis_header()
        result = solve(header, "f" * 64, 0, 31, timeout_ms=5000)
        self.assertEqual(result.status, "sat")
        self.assertIn(result.nonce, range(32))
        candidate = bytearray(header)
        candidate[76:80] = result.nonce.to_bytes(4, "little")
        expected = hashlib.sha256(hashlib.sha256(candidate).digest()).digest()[::-1].hex()
        self.assertEqual(result.hash, expected)

    def test_symbolic_hash_matches_independent_sha256d(self):
        import z3
        header = genesis_header()
        nonce = z3.BitVec("test_nonce", 32)
        expression = _hash_expression(z3, header, nonce)
        for value in (0, 1, GENESIS_NONCE, 0xFFFFFFFF):
            candidate = bytearray(header)
            candidate[76:80] = value.to_bytes(4, "little")
            expected = int.from_bytes(
                hashlib.sha256(hashlib.sha256(candidate).digest()).digest(), "little"
            )
            actual = z3.simplify(z3.substitute(expression, (nonce, z3.BitVecVal(value, 32))))
            self.assertEqual(actual.as_long(), expected)

    def test_stop_and_bounds_are_explicit(self):
        stopped = solve(genesis_header(), GENESIS_HASH, 0, 0, stop_requested=lambda: True)
        self.assertEqual(stopped.status, "cancelled")
        calls = [0]

        def stop_after_setup():
            calls[0] += 1
            return calls[0] >= 2

        interrupted = solve(genesis_header(), GENESIS_HASH, 0, 0, stop_requested=stop_after_setup)
        self.assertEqual(interrupted.status, "cancelled")
        with self.assertRaisesRegex(ValueError, "at most"):
            solve(genesis_header(), "f" * 64, 0, MAX_NONCE_CANDIDATES)
        with self.assertRaisesRegex(ValueError, "80 serialized"):
            solve(bytes(79), "f" * 64, 0, 0)


if __name__ == "__main__":
    unittest.main()

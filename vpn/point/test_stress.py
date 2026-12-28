"""Fast checks only. These never start a container or send network traffic."""
import unittest
from unittest.mock import Mock, patch

from stress import Node, allocation, health, metrics, verify_contexts


class StressTest(unittest.TestCase):
    def test_distribution(self):
        self.assertEqual(list(allocation(list("abcde"), 300).values()), [60] * 5)
        self.assertEqual(list(allocation(list("abcd"), 201).values()), [51, 50, 50, 50])
        self.assertEqual(allocation(["lab@test-engine"], 64), {"lab@test-engine": 64})

    def test_invalid_targets(self):
        for names, users in [([], 1), (["a", "a"], 5), (["a"], 0), (["a"], 65),
                             (list("abcde"), 301), (list("abcdefghi"), 200),
                             (["https://example.com"], 1), (["a@-flag"], 2),
                             (["127.0.0.1"], 10), (["a@b@c"], 4)]:
            with self.subTest(names=names, users=users), self.assertRaises(ValueError):
                allocation(names, users)

    @patch("stress.docker")
    def test_incompatible_engine(self, docker):
        docker.side_effect = ["arm", "ssh://lab", "amd64"]
        with self.assertRaisesRegex(ValueError, "architecture"):
            verify_contexts(["node@lab"])
        docker.side_effect = ["arm", "tcp://lab"]
        with self.assertRaisesRegex(ValueError, "SSH"):
            verify_contexts(["node@lab"])

    def test_detects_worker_replacement_and_oom(self):
        old = dict(processes={str(i): "1" for i in range(5)}, oom=0)
        self.assertEqual(health(old, None), "healthy")
        self.assertEqual(health(dict(old, processes={}), old), "gateway stopped")
        self.assertIn("changed", health(dict(old, processes={**old["processes"], "1": "2"}), old))
        self.assertIn("memory", health(dict(old, oom=1), old))

    def test_phase_ignores_earlier_replies_and_detects_silent_user(self):
        before = dict(replies=[500, 2], seconds=10, histogram={"0": 502})
        after = dict(replies=[500, 22], seconds=12, histogram={"0": 502, "1": 19, "32": 1})
        phase = metrics(before, after, 1000)
        self.assertEqual(phase["min_per_user"], 0)
        self.assertEqual(phase["p95_ms_upper"], 2)
        self.assertEqual(phase["payload_mbps"], .08)
        self.assertIsNone(metrics(before, dict(before, seconds=11), 1000)["p95_ms_upper"])

    def test_lowering_limit_requires_graceful_drain(self):
        node = Node("lab", 60, None, None)
        self.addCleanup(node.log.close)
        node.capacity = Mock(return_value=dict(connected=60, limit=32, revision=0, drain=False,
                                               draining=28, available=0))
        node.command = Mock(return_value='{"oom":0,"processes":{"1":0,"2":0,"3":0,"4":0,"5":0}}')
        node.sample("lower32", 60)
        node.previous = None
        node.capacity.return_value["draining"] = 0
        with self.assertRaisesRegex(RuntimeError, "draining"):
            node.sample("lower32", 60)


if __name__ == "__main__":
    unittest.main()

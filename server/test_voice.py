"""Pet relay protocol checks with offline, final and missing transcripts."""

import time
import unittest
from unittest.mock import Mock

from voice import Relay, board_text, describe, parse_state, recognize_intent, serve


class TestVoice(unittest.TestCase):
    def test_punctuated_questions(self):
        self.assertEqual(recognize_intent("Where are you?"), "L")
        self.assertEqual(recognize_intent("Do you need a bath?"), "B")

    def test_cancel_timeout_and_next_turn(self):
        responses = []
        transcripts = iter([None, "Do you need a bath?"])
        relay = Relay(responses.append, lambda pcm: next(transcripts))
        packet = "@A" + "ab" * 640 + "\n"
        relay.receive("@B00000001\n" + packet * 12 + "@X\n@E\n")
        relay.receive("@B00000002\n" + packet * 12 + "@E\n")
        self.assertFalse(responses)
        relay.receive("@B00000003\n" + packet * 12 + "@E\n@E\n")
        self.assertEqual(responses, ["@R00000003B\n"])

    def test_cloud_stream_and_short_press(self):
        cloud = Mock()
        cloud.final_transcript.return_value = "Do you need a bath?"
        cloud.agent_reply.return_value = None
        responses = []
        relay = Relay(responses.append, None, cloud)
        packet = "@A" + "ab" * 640 + "\n"
        relay.receive("@B00000001\n" + packet * 4 + "@E\n")
        self.assertFalse(responses)
        cloud.play.assert_not_called()
        relay.receive("@B00000002\n" + packet * 71)
        self.assertEqual(cloud.play.call_count, 2)
        relay.receive("@E\n")
        self.assertEqual([len(call.args[0]) // 640 for call in cloud.play.call_args_list], [60, 10, 1])
        self.assertEqual([call.kwargs["first"] for call in cloud.play.call_args_list], [True, False, False])
        self.assertEqual(responses, ["@R00000002B\n"])

    def test_heartbeat_during_renewal(self):
        sent = []
        cloud = Mock(used=False, state={}, asked=None)

        def prepare():
            if cloud.prepare.call_count == 1:
                cloud.renew_at = 0  # the first session has already reached its idle limit
            else:
                time.sleep(2.5)  # a slow renewal must not starve the board's 4 s relay lease
                cloud.renew_at = time.monotonic() + 140

        cloud.prepare.side_effect = prepare
        receives = iter(["", ""])
        with self.assertRaises(StopIteration):
            serve(sent.append, lambda: next(receives), cloud)
        self.assertEqual(cloud.prepare.call_count, 2)
        self.assertGreaterEqual(sent.count("@V\n"), 3)

    def test_agent_reply_follows_topic_reply(self):
        cloud = Mock(state={})
        cloud.final_transcript.return_value = "Do you need a bath?"
        cloud.agent_reply.return_value = "Yes please! I\u2019m a bit muddy @home.\n"
        responses = []
        relay = Relay(responses.append, None, cloud)
        packet = "@A" + "ab" * 640 + "\n"
        relay.receive("@B0000000a hunger=20;clean=40;happy=75;energy=60;home=Lagoon;name=Bo{{x}}\n" + packet * 12 + "@E\n")
        self.assertEqual(responses, ["@R0000000aB\n", "@T0000000aYes please! I'm a bit muddy home.\n"])
        self.assertEqual(cloud.state["name"], "Box")
        self.assertEqual(describe(cloud.state)["clean"], "dirty")

    def test_idle_state_and_old_firmware(self):
        cloud = Mock(state={})
        relay = Relay(Mock(), None, cloud)
        relay.receive("@S hunger=70;clean=90;happy=30;energy=10;home=Meadow;name=Bo\n")
        self.assertEqual(describe(cloud.state), {"hunger": "hungry", "clean": "clean", "energy": "tired",
                                                 "happy": "sad", "home": "Meadow", "name": "Bo"})
        relay.receive("@B0000000b\n")
        self.assertIsNone(describe(cloud.state))
        self.assertEqual(parse_state("hunger=999;clean=x"), {"hunger": "100"})
        self.assertEqual(len(board_text("a" * 200)), 90)

if __name__ == "__main__":
    unittest.main()

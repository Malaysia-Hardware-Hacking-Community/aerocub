"""Pet relay protocol checks with offline, final and missing transcripts."""

import unittest
from unittest.mock import Mock

from voice import Relay, recognize_intent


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


if __name__ == "__main__":
    unittest.main()

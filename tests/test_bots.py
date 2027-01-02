"""The bots of the host: what calls them, what does not, and who may change them. Claude Code is tests/fake_claude.py."""
import json
import os
import unittest
from unittest.mock import patch

from editor import wait_until
from host import HostTest
from test_agent import CLAUDE, OPEN, AgentTest
from test_pull_requests import FAKE, HUB, LAB, pull, repository, world

WRITES = "x|pause 3|say "  # the frame of the message is the first step of the fake, and the turn lasts long enough to be seen


def bot(name, text, **more):
    return {"id": name, "name": name, "isOn": True, "when": "ended", "folder": "", "isNew": False, "longerThan": 0, "minute": 0, "isWorkday": False, "text": text, **more}


class BotsTest(HostTest, AgentTest):
    forge = ()

    def deeds(self):
        return json.loads((self.store / "host" / "bots" / "bots.json").read_text(encoding="utf-8"))["deeds"]

    def work(self, script, *bots, more=(), most=10):
        """Opens a window with these bots and lets its agent do the script."""
        self.forget()
        self.scripts(t=script)
        place = self.store / "host" / "bots"
        place.mkdir(parents=True, exist_ok=True)
        (place / "bots.json").write_text(json.dumps({"bots": bots, "deeds": []}), encoding="utf-8")
        steps = [part for step in (*OPEN, "type do t", "key enter", *more, "wait 1000000") for part in ("--step", step)]
        return self.window(None, "--claude", str(CLAUDE), "--accounts", str(self.home), "--set", "bots.enabled=true", "--set", f"bots.most={most}", *self.forge, *steps)[1]

    def stay(self, count, seconds=15):
        """There are so many messages, and no more in this time."""
        wait_until(lambda: len(self.deeds()) >= count, 60, f"{count} messages were not sent")
        with self.assertRaises(AssertionError):
            wait_until(lambda: len(self.deeds()) > count, seconds, "as it has to be")
        self.assertEqual(len(self.deeds()), count)

    def test_it_writes_once_after_a_turn_and_not_after_its_own(self):
        editor = self.work("pause 2|say done", bot("Reviewer", WRITES + "reviewed"))
        self.stay(1)
        self.assertEqual((self.deeds()[0]["bot"], self.deeds()[0]["problem"]), ("Reviewer", ""))
        editor.window_input(steps=["until bot Reviewer"])
        self.assertNotIn("reviewed", self.log())

    def test_a_new_conversation_of_a_bot_calls_none_either(self):
        self.work("pause 2|say done", bot("Reviewer", WRITES + "reviewed", isNew=True))
        self.stay(1)

    def test_after_a_failure_it_tries_twice(self):
        self.work("pause 2|fail broken", bot("Again", "x|pause 3|fail broken again", when="failed"), bot("Reviewer", WRITES + "reviewed"))
        self.stay(2, 25)
        self.assertEqual({each["bot"] for each in self.deeds()}, {"Again"})

    def test_all_together_keep_the_limit_of_an_hour(self):
        self.work("pause 2|fail broken", bot("Again", "x|pause 3|fail broken again", when="failed"), most=1)
        wait_until(lambda: len(self.deeds()) == 2, 60, "the second one was not refused")
        self.assertIn("1 messages in this hour already", self.deeds()[0]["problem"])

    def test_it_is_quiet_after_a_stop_a_question_and_a_short_turn(self):
        reviewer = bot("Reviewer", WRITES + "reviewed")
        for script, more, bots in (("wait", ("wait 300", "key escape"), [reviewer]), ('ask Bash {"command": "git push"}|say done', (), [reviewer]), ("pause 2|say done", (), [{**reviewer, "longerThan": 600}]), ("pause 2|say done", (), [{**reviewer, "isOn": False}]), ("pause 2|say done", (), [{**reviewer, "folder": "C:/another"}])):
            with self.subTest(script=script, bots=bots):
                editor = self.work(script, *bots, more=more)
                with self.assertRaises(AssertionError):
                    wait_until(self.deeds, 15, "as it has to be")
                editor.close(unsaved="lose")

    def test_only_the_person_changes_a_bot(self):
        editor = self.work("say done")
        window = self.line("window")
        for role in ("agent", "assistant", "bar"):
            self.refuses("may not ask for bots.save", self.line(role).call, "bots.save", press="00" * 32, bot=bot("Mine", "say x"))
        self.refuses("could not say that its button was pressed", window.call, "bots.save", press="00" * 32, bot=bot("Mine", "say x"))
        self.refuses("could not say that its button was pressed", window.call, "bots.remove", press="00" * 32, id="Mine")
        self.refuses("Only the person changes bots.enabled", editor.call, "set_settings", values={"bots.enabled": False})
        self.refuses("Only the host of the editor asks for this", editor.call, "take_bot", bot="Mine", text="say x")

    def test_an_agent_proposes_a_bot_and_only_the_person_saves_it(self):
        editor = self.work("say done")
        morning = {"name": "Morning", "text": "Run the tests", "when": "time", "time": "08:30", "isWorkday": True}
        for wrong, reason in (({"time": "25:00"}, "like 08:30"), ({"when": "always"}, "ended, failed or time"), ({"text": " "}, "needs a name")):
            self.refuses(reason, editor.call, "propose_bot", **{**morning, **wrong})
        self.assertFalse(editor.call("propose_bot", **morning)["isSaved"])
        editor.window_input(steps=["see Words of the bot"])
        self.refuses("has a bot open", editor.call, "propose_bot", **morning)
        kept = json.loads((self.store / "host" / "bots" / "bots.json").read_text(encoding="utf-8"))["bots"]
        self.assertNotIn("Morning", [each["name"] for each in kept])

    def test_it_works_on_what_happens_to_pull_requests(self):
        """The first look only learns how things are. A title never comes to an agent, and what a stranger wrote is only reviewed."""
        forge, pulls = self.place / "forge", self.store / "pulls"
        for each in (forge, pulls):
            each.mkdir(parents=True, exist_ok=True)
        mine, lab = pull(7, "SAY THIS", own=True), pull(3, "SAY THIS", LAB, author="someone")
        red = [{**mine, "checks": "FAILURE"}, {**lab, "merge": "REQUESTED_CHANGES"}, pull(8, "SAY THIS", commit="b2")]
        (forge / "worlds.json").write_text(json.dumps([world(mine, lab, pull(6, "Old")), world(*red, pull(6, "Old"))]), encoding="utf-8")
        state = {"repositories": [repository(HUB), repository(LAB)]}
        (pulls / "state.json").write_text(json.dumps(state), encoding="utf-8")
        self.enterContext(patch.dict(os.environ, {"FAKE_FORGE": str(forge)}))
        where = {"when": "pull", "folder": self.folder.as_posix()}
        self.forge = ("--forge", str(FAKE))
        self.work("say done", bot("Checks", "say seen", moment="checks", repository=HUB, **where), bot("Changes", "say seen", moment="changes", repository=LAB, **where), bot("Review", "", when="pull", moment="new", repository=""))
        wait_until(lambda: "#6" in (pulls / "list.json").read_text(encoding="utf-8") if (pulls / "list.json").exists() else False, 60, "nobody asked")
        self.stay(0, 5)
        kept = json.loads((pulls / "state.json").read_text(encoding="utf-8"))
        (pulls / "state.json").write_text(json.dumps({**kept, "wanted": kept.get("wanted", 0) + 1}), encoding="utf-8")
        self.stay(3)
        self.assertEqual({(each["bot"], each["title"]) for each in self.deeds()}, {("Checks", f"{HUB}#7"), ("Changes", f"{LAB}#3"), ("Review", f"{HUB}#8")})
        said = "".join(each.read_text(encoding="utf-8") for each in self.home.rglob("*.jsonl") if each.name != "reviews.jsonl")
        self.assertIn(f"this is about {HUB}#7 from the branch work", said)
        self.assertNotIn("SAY THIS", said)

    def test_what_a_bot_needs_is_said(self):
        self.work("say done")
        window = self.line("window")
        for changed, said in (({"name": " "}, "Give the bot a name"), ({"text": ""}, "Write what the bot says"), ({"when": "never"}, "does not say when"), ({"when": "time"}, "needs a project"), ({"when": "pull", "moment": "checks"}, "Choose the project"), ({"when": "pull", "moment": "checks", "folder": "C:/x"}, "Choose the repository"), ({"when": "pull", "moment": "sometimes"}, "what has to happen"), ({"text": "x" * 5000}, "too long")):
            self.refuses(said, window.call, "bots.save", press="00" * 32, bot={**bot("Mine", "say x"), **changed})


if __name__ == "__main__":
    unittest.main()

"""The page for the phone: who gets in, what it shows of a real window, and what it changes there.

Claude Code is tests/fake_claude.py and Tailscale is tests/fake_tailscale.py, so nothing of the person is touched. The page itself is
asked as a browser asks it, and looked at by hand.
"""
import base64
import http.client
import json
import os
from pathlib import Path
import socket
import threading
from unittest.mock import patch

from editor import nexteditor, wait_until
from host import HostTest
from test_agent import CLAUDE, OPEN, AgentTest, agent

TAILSCALE = Path(__file__).with_name("fake_tailscale.py")
PUSH = 'ask Bash {"command": "git push origin main", "description": "Pushes the branch"}'  # npm test is no risk, and needs one press
ME, NAME = "ana@example.com", "studio.tail1234.ts.net"


def free_port():
    with socket.socket() as look:
        look.bind(("127.0.0.1", 0))
        return look.getsockname()[1]


class PhoneBase(HostTest):
    def setUp(self):
        super().setUp()
        self.port = free_port()
        self.net = self.folder / "tailscale"
        self.net.mkdir()
        self.tailscale()
        self.enterContext(patch.dict(os.environ, {"FAKE_TAILSCALE": str(self.net)}))
        self.on = ("--set", "phone.enabled=true", "--set", f"phone.port={self.port}", "--set", f"phone.tailscale={TAILSCALE.as_posix()}")

    def tailscale(self, **more):
        (self.net / "tailscale.json").write_text(json.dumps({"state": "Running", "name": NAME, "login": ME, **more}), encoding="utf-8")

    def calls(self):
        try:
            return [json.loads(line) for line in (self.net / "calls.jsonl").read_text(encoding="utf-8").splitlines()]
        except OSError:
            return []

    def ask(self, path, body=None, cookie="", timeout=60, **headers):
        """Status, answer and cookie, as a browser of this computer gets them. Another header takes the place of its own."""
        line = http.client.HTTPConnection("127.0.0.1", self.port, timeout=timeout)
        host = headers.get("host", f"127.0.0.1:{self.port}")
        sent = {"host": host, **({"cookie": cookie} if cookie else {})}
        if body is not None:
            sent |= {"content-type": "application/json", "origin": f"{'https' if 'tailscale_user_login' in headers else 'http'}://{host}"}
        sent |= {name.replace("_", "-"): value for name, value in headers.items()}
        try:
            line.request("GET" if body is None else "POST", path, None if body is None else json.dumps(body), {name: value for name, value in sent.items() if value is not None})
            reply = line.getresponse()
            text = reply.read().decode()
            return reply.status, json.loads(text) if path.startswith("/api/") else text, reply.getheader("set-cookie") or ""
        finally:
            line.close()

    def picture(self, path, cookie):
        line = http.client.HTTPConnection("127.0.0.1", self.port, timeout=60)
        try:
            line.request("GET", path, headers={"cookie": cookie})
            reply = line.getresponse()
            return reply.status, reply.getheader("content-type"), reply.read()
        finally:
            line.close()

    def far(self, login=ME):
        """The headers of a request that came through Tailscale."""
        return {"host": f"{NAME}:{self.port}", "tailscale_user_login": login, "x_forwarded_for": "100.64.0.7"}


class DoorTest(PhoneBase):
    """A host alone. The process of the test stands for its window, which has no pipe, so nobody can press there."""

    def setUp(self):
        super().setUp()
        self.agent = self.host(*self.on)
        self.page = self.agent.playing("window")
        wait_until(lambda: self.page.call("phone.state")["tailscale"]["login"], 30, "Tailscale was not looked at")

    def test_off_listens_nowhere(self):
        other = free_port()
        self.assertNotEqual(other, self.port)
        with self.assertRaises(OSError):
            http.client.HTTPConnection("127.0.0.1", other, timeout=5).request("GET", "/")

    def test_the_page_is_there_and_loads_nothing_from_elsewhere(self):
        status, text, _ = self.ask("/")
        self.assertEqual(status, 200)
        self.assertNotIn("http://", text)
        self.assertNotIn("https://", text)
        for name in ("page.js", "page.css", "icon.svg", "manifest.json"):
            self.assertEqual(self.ask("/" + name)[0], 200, name)
        self.assertEqual(self.ask("/../devices.json")[0], 404)
        self.assertEqual(self.ask("/api/nothing")[0], 401)

    def test_only_this_computer_and_the_person_in_tailscale_are_let_in(self):
        reasons = {
            "only for this computer": {"host": "evil.example.com"},
            "not for the internet": {**self.far(), "tailscale_funnel_request": "?1"},
            "Only Tailscale may bring": {"x_forwarded_for": "203.0.113.9"},
            "Only the person": self.far("bob@example.com"),
        }
        for reason, headers in reasons.items():
            status, answer, _ = self.ask("/api/state", **headers)
            self.assertEqual(status, 403, reason)
            self.assertIn(reason, answer["error"])
        self.assertEqual(self.ask("/api/state", **{**self.far(), "tailscale_user_login": None})[0], 403)
        for headers in ({}, self.far()):
            self.assertEqual(self.ask("/api/state", **headers)[:2], (401, {"error": "This phone is not connected"}))
            self.assertEqual(self.ask("/api/state", cookie="nextphone=" + "0" * 64, **headers)[0], 401)

    def test_another_page_cannot_ask_for_a_change(self):
        for headers in ({"origin": "https://evil.example.com"}, {"origin": None}, {"content_type": "text/plain"}):
            status, answer, _ = self.ask("/api/pair", {"code": "12345678"}, **headers)
            self.assertEqual((status, answer["error"]), (403, "Only the page of this address may ask for that"))

    def test_without_a_press_nobody_gets_a_code(self):
        for role in ("agent", "assistant", "bar"):
            for method, more in (("phone.state", {}), ("phone.code", {"press": "00" * 32}), ("phone.allow", {"press": "00" * 32, "isAllowed": True}), ("phone.share", {"press": "00" * 32, "isOn": True})):
                self.refuses("may not ask for " + method, self.line(role).call, method, **more)
        for method, more in (("phone.code", {}), ("phone.allow", {"isAllowed": True}), ("phone.share", {"isOn": True})):
            self.refuses("could not say that its button was pressed", self.page.call, method, press="00" * 32, **more)
        self.assertEqual(self.ask("/api/pair", {"code": "12345678"})[0], 409)
        self.assertFalse([call for call in self.calls() if call[:2] == ["serve", "--bg"]])

    def test_a_port_in_use_changes_nothing_for_the_phone(self):
        """Windows also keeps whole ranges of ports for its containers, and refuses them in the same way."""
        taken = free_port()
        with socket.socket() as other:
            other.bind(("127.0.0.1", taken))
            other.listen()
            self.agent.call("shutdown")
            self.port = taken
            page = self.host("--set", "phone.enabled=true", "--set", f"phone.port={taken}", "--set", f"phone.tailscale={TAILSCALE.as_posix()}").playing("window")
            state = wait_until(lambda: (now := page.call("phone.state"))["tailscale"]["login"] and now, 30, "nothing listens")
            self.assertNotEqual(state["port"], taken)
            self.assertEqual((state["problem"], state["tailscale"]["address"]), ("", f"https://{NAME}:{taken}/"))
            self.port = state["port"]
            self.assertEqual(self.ask("/")[0], 200)

    def test_what_is_wrong_with_tailscale_is_said(self):
        for known, said in (({"state": "NeedsLogin"}, "not signed in"), ({"state": "Stopped"}, "Tailscale is off"), ({"tags": ["tag:server"]}, "no person"), ({"name": ""}, "MagicDNS")):
            self.tailscale(**known)
            net = wait_until(lambda said=said: (now := self.page.call("phone.state", looks=True)["tailscale"]) and said in now["problem"] and now, 20, said)
            self.assertEqual(net["address"], "")
            self.assertEqual(self.ask("/api/state", **self.far())[0], 503)


class PhoneTest(PhoneBase, AgentTest):
    """A real window, whose buttons the steps of the check press as the person does."""

    def open_window(self, script, *more):
        self.forget()
        self.scripts(t=script)
        pairs = ["run phone.connect", "see New code", "wait 5", 'click "New code"', "see Code to type", "see Allow", "wait 5", 'click "Allow"', "wait 30", 'click "Close"']
        steps = [part for step in (*OPEN, *pairs, *more, "wait 1000000") for part in ("--step", step)]
        _, editor = self.window(None, "--claude", str(CLAUDE), "--accounts", str(self.home), *self.on, *steps)
        self.page = self.line("window")
        return editor

    def pair(self, **headers):
        """Connects a browser and gives its cookie."""
        code = wait_until(lambda: self.page.call("phone.state")["code"], 60, "no code was made")
        wrong = "00000000" if code != "00000000" else "11111111"
        self.assertIn("not the code", self.ask("/api/pair", {"code": wrong}, **headers)[1]["error"])
        status, answer, cookie = self.ask("/api/pair", {"code": code[:4] + " " + code[4:]}, user_agent="Mozilla/5.0 (iPhone)", **headers)
        self.assertEqual((status, answer), (200, {}))
        for part in ("HttpOnly", "SameSite=Strict"):
            self.assertIn(part, cookie)
        self.assertEqual("Secure" in cookie, bool(headers))
        self.assertEqual(self.ask("/api/pair", {"code": code}, **headers)[0], 409)  # it counts once
        return cookie.split(";")[0]

    def talk(self, cookie, **headers):
        """The first conversation that the page shows, with its window."""
        def look():
            status, state, _ = self.ask("/api/state", cookie=cookie, **headers)
            self.assertEqual(status, 200)
            window = state["windows"][0]
            return window, window["conversations"][0]
        return look

    def test_a_phone_sees_each_step_and_writes(self):
        editor = self.open_window("say **Hello** you|" + agent("castle", seconds=1) + "|say done", 'type do t', "key enter")
        far = self.far()
        cookie = self.pair(**far)
        look = self.talk(cookie, **far)
        window, talk = wait_until(lambda: (now := look())[1].get("answer") and now, 60, "nothing was answered")
        path = f"/api/conversation?process={window['process']}&session={talk['session']}"
        shown = wait_until(lambda: (now := self.ask(path, cookie=cookie, **far)[1])["agents"] and now["entries"][-1].get("text", "").startswith("castle") and now, 60, "the agent did not end")
        said = [(entry["kind"], entry.get("text")) for entry in shown["entries"]]
        self.assertIn(("person", "do t"), said)
        self.assertIn(("text", "**Hello** you"), said)
        castle = next(each for each in shown["agents"] if each["name"] == "castle")
        self.assertEqual(castle["state"], "done")
        steps = self.ask(f"{path}&agent={castle['tool']}", cookie=cookie, **far)[1]["entries"]
        self.assertTrue(steps)
        for entry in steps:
            if entry["kind"] == "tool":
                self.assertEqual(self.ask(f"/api/step?process={window['process']}&session={talk['session']}&tool={entry['tool']['id']}", cookie=cookie, **far)[0], 200)
        self.assertEqual(self.ask("/api/say", {"process": window["process"], "session": talk["session"], "text": "say from afar"}, cookie, **far)[:2][0], 200)
        editor.window_input(steps=["until Said by you from the phone"])
        self.assertEqual(self.ask("/api/say", {"process": window["process"], "session": talk["session"], "text": "  "}, cookie, **far)[0], 400)
        self.refuses("Only the host of the editor asks for this", editor.call, "conversation", session=talk["session"])
        log = self.log()
        self.assertIn("wrote to a conversation", log)
        self.assertNotIn("from afar", log)
        # The cookie counts only for who it was given to, and ends with the phone.
        self.assertEqual(self.ask("/api/state", cookie=cookie)[0], 401)
        self.assertEqual(self.ask("/api/leave", {}, cookie, **far)[0], 200)
        self.assertEqual(self.ask("/api/state", cookie=cookie, **far)[0], 401)
        self.assertEqual(self.page.call("phone.state")["devices"], [])

    def test_pictures_go_both_ways_and_the_phone_stops_an_answer(self):
        drawn = Path(__file__).parents[1] / "src/nexthost/phone/icon.png"
        data = drawn.read_bytes()
        self.open_window("tool Bash " + json.dumps({"command": "draw", "answer": "drawn", "picture": drawn.as_posix()}) + "|wait", "type do t", "key enter")
        cookie = self.pair()
        look = self.talk(cookie)
        window, talk = wait_until(lambda: (now := look())[1].get("session") and now, 60, "no conversation began")
        where = {"process": window["process"], "session": talk["session"]}
        path = "process={process}&session={session}".format(**where)

        def entries():
            return self.ask("/api/conversation?" + path, cookie=cookie)[1]["entries"]

        tool = wait_until(lambda: next((each for each in entries() if each.get("pictures")), None), 60, "the picture did not come")["tool"]["id"]
        self.assertEqual(self.picture(f"/api/picture?{path}&tool={tool}&index=0", cookie), (200, "image/png", data))
        self.assertEqual(self.picture(f"/api/picture?{path}&tool={tool}&index=1", cookie)[0], 409)
        self.assertEqual(self.picture(f"/api/picture?{path}&tool={tool}&index=0", "")[0], 401)
        self.assertEqual(self.ask("/api/stop", where)[0], 401)
        self.assertEqual(self.ask("/api/stop", where, cookie)[0], 200)
        wait_until(lambda: look()[1]["state"] != "working", 60, "the answer goes on")
        self.assertEqual(self.ask("/api/stop", where, cookie)[0], 409)
        for pictures, status in ((["aGVsbG8="], 409), ([5], 409), (["a"] * 7, 413)):
            self.assertEqual(self.ask("/api/say", {**where, "text": "look", "pictures": pictures}, cookie)[0], status)
        self.assertEqual(self.ask("/api/say", {**where, "text": "", "pictures": [base64.b64encode(data).decode()]}, cookie)[0], 200)
        sent = wait_until(lambda: next((each for each in entries() if each["kind"] == "person" and each.get("pictures")), None), 60, "the photo did not arrive")
        status, kind, got = self.picture(f"/api/picture?{path}&number={sent['number']}&index=0", cookie)
        self.assertEqual((status, kind, got[:4]), (200, "image/png", b"\x89PNG"))

    def test_a_yes_from_the_phone_lets_the_tool_run(self):
        self.open_window(PUSH + "|say done", 'type do t', "key enter")
        cookie = self.pair()
        look = self.talk(cookie)
        window, talk = wait_until(lambda: (now := look())[1].get("question") and now, 60, "nothing was asked")
        given = {"process": window["process"], "session": talk["session"], "id": talk["question"]["id"], "choice": 0}
        self.assertTrue(talk["question"]["isRisky"])
        self.assertIn("once more", self.ask("/api/answer", given, cookie)[1]["error"])
        self.assertIn("not open any more", self.ask("/api/answer", {**given, "id": "another", "isSure": True}, cookie)[1]["error"])
        self.assertEqual(self.ask("/api/answer", {**given, "isSure": True}, cookie)[0], 200)
        wait_until(lambda: look()[1].get("answer") == "done", 60, "the tool did not run")

    def test_nobody_is_connected_without_the_yes_in_the_editor(self):
        """The code alone is not enough: an agent can take a picture of it."""
        self.forget()
        steps = [part for step in (*OPEN, "run phone.connect", "see New code", "wait 5", 'click "New code"', "wait 1000000") for part in ("--step", step)]
        _, editor = self.window(None, "--claude", str(CLAUDE), "--accounts", str(self.home), *self.on, *steps)
        self.page = self.line("window")
        code = wait_until(lambda: self.page.call("phone.state")["code"], 60, "no code was made")
        given = []
        asking = threading.Thread(target=lambda: given.append(self.ask("/api/pair", {"code": code}, timeout=10)) if self.page else None, daemon=True)
        with patch("threading.excepthook"):  # it gets no answer in its time
            asking.start()
            wait_until(lambda: self.page.call("phone.state")["asks"], 20, "the editor was not asked")
            with self.assertRaises(nexteditor.EditorError):
                editor.window_input(steps=['click "Allow"', "wait 30", "until Connected"])
            asking.join()
        self.assertEqual((given, self.page.call("phone.state")["devices"]), ([], []))

    def test_an_agent_cannot_change_the_settings_of_the_phone(self):
        _, editor = self.window(None, "--claude", str(CLAUDE), "--accounts", str(self.home))
        self.refuses("Only the person changes phone.enabled", editor.call, "set_settings", values={"phone.enabled": True})
        self.refuses("Only the person changes phone.port", editor.call, "set_settings", values={"phone.port": 5000})

    def test_an_agent_turns_tailscale_on_and_connects_nobody(self):
        self.tailscale(state="Stopped")
        _, editor = self.window(None, "--claude", str(CLAUDE), "--accounts", str(self.home), *self.on)
        done = editor.call("start_phone_page")
        self.assertEqual((done["isShared"], done["address"]), (True, f"https://{NAME}:{self.port}/"))
        self.assertIn(["up"], self.calls())
        state = self.line("window").call("phone.state")
        self.assertEqual((state["code"], state["devices"]), ("", []))

    def test_tailscale_gives_the_page_and_stops_with_it(self):
        steps = [part for step in (*OPEN, "run phone.connect", "see Share with my devices", "wait 5", 'click "Share with my devices"', "see Stop sharing", "wait 60", 'click "Turn it off"', "wait 1000000") for part in ("--step", step)]
        self.store.mkdir(exist_ok=True)
        (self.store / "settings.json").write_text(json.dumps({"phone.enabled": True}), encoding="utf-8")
        self.window(None, "--claude", str(CLAUDE), "--accounts", str(self.home), *self.on[2:], *steps)
        place = f"--https={self.port}"
        wait_until(lambda: ["serve", "--bg", "--yes", place, f"http://127.0.0.1:{self.port}"] in self.calls(), 60, "Tailscale was not asked")
        wait_until(lambda: ["serve", place, "off"] in self.calls(), 60, "Tailscale goes on with a page that is off")

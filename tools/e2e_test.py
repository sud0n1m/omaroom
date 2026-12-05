"""Verdict regressions: fixtures use the literal spike/SDK diagnostic grammar."""
from pathlib import Path
import sys
import unittest
sys.dont_write_bytecode = True
from e2e import verdicts, audio_phases
import json

A = """[host] Meetings API owned=true status=waiting
[host] fresh ZAK fetched, length=435 (value withheld)
SDK Start SDKError=0
state InMeeting: joined
SDK CanStartRawRecording SDKError=0
SDK StartRawRecording SDKError=0
SDK setExternalShareSource SDKError=0
SDK share onStartSend
SDK share sendShareFrame SDKError=0 1280x720 sent=75
SDK waiting room supported=true on-entry=true
SDK onWaitingRoomUserJoin userID=6 name=Omaroom-B
SDK AdmitToMeeting SDKError=0
AI on: smart_summary state=Started event=onSmartSummaryStateStarted call=none SDKError=none
SDK Leave(END_MEETING) SDKError=0
state Ended: ended
Self role: host; role changes: 0
Share test frames sent: 100; received test-pattern share frames: 0
Waiting room: seen=1 admitted=1; ended for all: yes
Subscribe-user: Omaroom-B; counter user=6 name=Omaroom-B decoded=50 undecoded=0 first=0 last=49 advanced=49 gaps=0 backwards=0
Video by permission: ungranted=0 granted=50 unknown=0 recording-active=50
Join timeout: no; interrupted: no
"""
B = """state InWaitingRoom: waiting
state InMeeting: joined
SDK setExternalVideoSource SDKError=0
SDK UnmuteVideo (virtual camera) SDKError=0
SDK virtual camera onStartSend
SDK sendVideoFrame SDKError=0 sent=75
error: createRenderer SDK error=12
SDK onMeetingStatusChanged MeetingStatus=7 result=2
state Ended: ended by host
Virtual camera frames sent: 100; received test-pattern frames: 0
Join timeout: no; interrupted: no
"""
AUDIO = """[audio-levels] user=6 rms_dbfs=-20 peak_dbfs=-17 source=per-user-pcm
[audio-levels] user=6 rms_dbfs=-120 peak_dbfs=-120 source=per-user-pcm
[audio-levels] user=6 rms_dbfs=-20 peak_dbfs=-17 source=per-user-pcm
[audio-levels] user=6 rms_dbfs=-120 peak_dbfs=-120 source=per-user-pcm
"""
A += "".join(line+"\n" for line in AUDIO.splitlines() for _ in range(5))
B += "SDK virtual mic send SDKError=0 sent=100\n"
OWNED = "owned=true status=waiting"
AUTH = "[auth] SUCCESS: AUTHRET_SUCCESS; sdk_error=0; auth_result=0"
CODES = {"a": 0, "b": 1, "owned": 0, "auth-a": 0, "auth-b": 0, "cleanup": 0}


def result(a=A, b=B, cleanup=OWNED, codes=None):
    return verdicts(a, b, OWNED, AUTH, AUTH, cleanup, codes or CODES)


class VerdictTest(unittest.TestCase):
    def test_live_success_with_expected_renderer_error(self):
        self.assertTrue(all(v == "PASS" for _, v, _ in result()))

    def test_missing_and_adverse_evidence_fails(self):
        cases = [
            ("Self role: host", "Self role: cohost", "Start as host with ZAK"),
            ("SDK StartRawRecording SDKError=0", "SDK StartRawRecording SDKError=12", "Host raw video without a prompt"),
            ("advanced=49", "advanced=0", "A receives B's frames and decodes the counter"),
            ("name=Omaroom-B decoded=50", "name=Ada decoded=50", "A receives B's frames and decodes the counter"),
            ("SDK AdmitToMeeting SDKError=0", "SDK AdmitToMeeting SDKError=12", "Waiting room admit"),
            ("SDK share sendShareFrame SDKError=0", "SDK share sendShareFrame SDKError=2", "Share send"),
            ("state=Started", "state=EnabledButNotStarted", "AI Companion smart-summary state"),
            ("state=Started", "state=FailedToStart", "AI Companion smart-summary state"),
            ("ended for all: yes", "ended for all: no", "End for all"),
        ]
        for old, new, question in cases:
            with self.subTest(question=question):
                rows = {q: v for q, v, _ in result(a=A.replace(old, new))}
                self.assertEqual(rows[question], "FAIL")

    def test_permission_callback_disqualifies_host_video(self):
        for line in ("RequestLocalRecordingPrivilege SDKError=0", "onLocalRecordingPrivilegeRequestStatus status=0"):
            rows = {q: v for q, v, _ in result(a=A + line)}
            self.assertEqual(rows["Host raw video without a prompt"], "FAIL")

    def test_camera_failure_after_start_is_not_hidden(self):
        rows = {q: v for q, v, _ in result(b=B + "SDK sendVideoFrame SDKError=2 sent=75\n")}
        self.assertEqual(rows["Virtual camera send (B)"], "FAIL")

    def test_na_only_with_explicit_evidence(self):
        rows = {q: v for q, v, _ in result(a=A.replace("state=Started", "state=NotSupported").replace("on-entry=true", "on-entry=false"), b=B.replace("state InWaitingRoom: waiting\n", ""))}
        self.assertEqual(rows["AI Companion smart-summary state"], "N-A")
        self.assertEqual(rows["Waiting room admit"], "N-A")
        self.assertTrue(all(v == "FAIL" for _, v, _ in verdicts("", "", "", "", "", "", {})))

    def test_b_must_end_remotely_and_cleanly(self):
        for suffix in ("local-leave: duration elapsed", "SDK Leave SDKError=0"):
            rows = {q: v for q, v, _ in result(b=B + suffix)}
            self.assertEqual(rows["End for all"], "FAIL")
        rows = {q: v for q, v, _ in result(b=B.replace("result=2", "result=0"))}
        self.assertEqual(rows["End for all"], "FAIL")
        rows = {q: v for q, v, _ in result(b=B + "error: different failure\n")}
        self.assertEqual(rows["Two processes complete"], "FAIL")
        for code in (-6, -11, 124):
            rows = {q: v for q, v, _ in result(codes={**CODES, "b": code})}
            self.assertEqual(rows["Two processes complete"], "FAIL")

    def test_audio_failure_does_not_mean_process_failure(self):
        a = "\n".join(line for line in A.splitlines() if "[audio-levels]" not in line)
        a += "\nAudio level readings: 0 (no per-user PCM received)\n"
        rows = {q:v for q,v,_ in result(a=a, codes={**CODES,"a":1})}
        self.assertEqual(rows["Audio levels"], "FAIL")
        self.assertEqual(rows["Two processes complete"], "PASS")
        for code in (-6,-11,124,2):
            self.assertEqual({q:v for q,v,_ in result(a=a,codes={**CODES,"a":code})}["Two processes complete"], "FAIL")
        self.assertEqual({q:v for q,v,_ in result(a=a.replace("state Ended:","state Failed:"),codes={**CODES,"a":1})}["Two processes complete"], "FAIL")

    def test_cleanup_and_preflight_exit_codes(self):
        self.assertIn(("Cleanup", "FAIL"), [(q, v) for q, v, _ in result(cleanup="owned=true status=started")])
        for key in ("owned", "auth-a", "auth-b", "cleanup"):
            self.assertTrue(any(v == "FAIL" for _, v, _ in result(codes={**CODES, key: 1})))

    def test_shutdown_state_does_not_hide_success(self):
        rows = result(a=A + "AI off: smart_summary state=Unknown event=onMeetingStatusChanged call=none SDKError=none; meeting ended\n")
        self.assertTrue(all(v == "PASS" for _, v, _ in rows))

    def test_arbitrary_secrets_never_enter_table(self):
        secret = "eyJfake-secret access_token=opaque-do-not-print"
        rows = result(a=A.replace("state=Started", "state=Started " + secret) + "\nchat: " + secret, b=B + "\n" + secret)
        self.assertNotIn("fake-secret", repr(rows))
        self.assertNotIn("opaque-do-not-print", repr(rows))


class LiveFixtureTest(unittest.TestCase):
    def setUp(self):
        root = Path(__file__).parent / "fixtures/e2e-live-2026-09-25"
        self.logs = [(root / (key + ".log")).read_text() for key in
                     ("a", "b", "owned", "auth-a", "auth-b", "cleanup")]

    def rows(self):
        return {q: v for q, v, _ in verdicts(*self.logs, CODES)}

    def test_live_run_has_only_the_real_counter_failure(self):
        rows = self.rows()
        self.assertEqual([q for q, v in rows.items() if v != "PASS"],
                         ["A receives B's frames and decodes the counter", "Audio levels"])

    def test_host_video_still_requires_received_frames(self):
        self.logs[0] = self.logs[0].replace("granted=1532", "granted=0")
        self.assertEqual(self.rows()["Host raw video without a prompt"], "FAIL")

    def test_camera_still_rejects_midstream_failure(self):
        self.logs[1] += "\nSDK virtual camera sendVideoFrame SDKError=2 sent=1686 attempted=1688\n"
        self.assertEqual(self.rows()["Virtual camera send (B)"], "FAIL")

    def test_camera_startup_error_needs_renegotiation(self):
        self.logs[1] = self.logs[1].replace("virtual camera onPropertyChange", "missing property event")
        self.assertEqual(self.rows()["Virtual camera send (B)"], "FAIL")

    def test_admission_requires_b_inmeeting_and_a_admission(self):
        for role, old in ((1, "state InMeeting:"), (0, "AdmitToMeeting SDKError=0"),
                          (0, "name=Omaroom-B")):
            original = self.logs[role]
            self.logs[role] = original.replace(old, "missing evidence")
            self.assertEqual(self.rows()["Waiting room admit"], "FAIL")
            self.logs[role] = original


class AudioVerdictTest(unittest.TestCase):
    def test_reject_wrong_user_fallback_constant_and_single_cycle(self):
        for a in (A.replace("[audio-levels] user=6", "[audio-levels] user=7"),
                  A.replace("source=per-user-pcm", "source=activity"),
                  A.replace("rms_dbfs=-120", "rms_dbfs=-20"),
                  A.replace("rms_dbfs=-20", "rms_dbfs=-120"),
                  A[:A.find("[audio-levels]")] + "".join(line+"\n" for line in AUDIO.splitlines()[:3] for _ in range(5))):
            self.assertEqual(dict((q,v) for q,v,_ in result(a=a))["Audio levels"], "FAIL")


class RelativeAudioTest(unittest.TestCase):
    def test_attenuated_and_offset_invariant(self):
        for high,low in ((-20,-120),(-65,-88),(-50,-65),(-5,-45)):
            cycles,h,l = audio_phases(([high]*10+[low]*10)*3)
            self.assertEqual(cycles,3)
            self.assertEqual((h,l),(high,low))
        a=A.replace("rms_dbfs=-20", "rms_dbfs=-65").replace("rms_dbfs=-120", "rms_dbfs=-88")
        row=next(row for row in result(a=a) if row[0]=="Audio levels")
        self.assertEqual(row[1],"PASS")
        self.assertIn("high median=-65.0 dBFS; low median=-88.0 dBFS; contrast=23.0 dB",row[2])

    def test_no_false_cycles(self):
        for values in ([(-88 + (i%5)*.2) for i in range(100)],
                       [-65]*10+[-88]*10,
                       ([-65]+[-88]*10)*4,
                       ([-74]*10+[-88]*10)*4,
                       [-88]*40, [-20]*40, [-20,-88]*4):
            self.assertLess(audio_phases(values)[0],2)

    def test_live_6_suppressed_pcm_still_fails(self):
        values=json.loads((Path(__file__).parent/"fixtures/audio-live-6-2026-09-26.json").read_text())
        cycles,high,low=audio_phases(values)
        self.assertEqual(cycles,0)
        self.assertLess(high-low,15)


class CurrentLiveFixtureTest(unittest.TestCase):
    def test_current_media_and_final_camera_stop(self):
        root = Path(__file__).parent / "fixtures/e2e-live-2026-09-26"
        logs = [(root / (key + ".log")).read_text() for key in
                ("a", "b", "owned", "auth-a", "auth-b", "cleanup")]
        rows = {q:v for q,v,_ in verdicts(*logs, CODES)}
        self.assertEqual(rows["Virtual camera send (B)"], "PASS")
        self.assertEqual(rows["Share send"], "PASS")
        self.assertEqual(rows["Audio levels"], "FAIL")  # historical run had no tone
        for old,new in (("virtual camera onUninitialized", "missing"),
                        ("SDKError=2 sent=1348", "SDKError=3 sent=1348"),
                        ("SDKError=0 sent=750", "SDKError=2 sent=750")):
            changed = logs.copy(); changed[1] = changed[1].replace(old,new)
            self.assertEqual({q:v for q,v,_ in verdicts(*changed,CODES)}["Virtual camera send (B)"], "FAIL")


if __name__ == "__main__":
    unittest.main()

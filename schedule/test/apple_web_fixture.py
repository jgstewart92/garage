"""Run the acceptance page script on two Linux Firefox/C host launches using a disposable garage."""
import argparse
import json
import sqlite3
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "web" / "test"))
from browser_check import Firefox
from native_browser_check import host


def run_fixture(browser, base, fixture):
    browser.go(base)
    browser.js("""
        window.fixtureReports = [];
        window.webkit = {messageHandlers:{scheduleTest:{
            postMessage(value) { window.fixtureReports.push(JSON.parse(value)); }
        }}};
    """ + fixture)
    deadline = time.monotonic() + 32
    while time.monotonic() < deadline:
        reports = browser.js("return window.fixtureReports")
        if reports:
            assert len(reports) == 1 and reports[0]["ok"], reports
            return reports[0]
        time.sleep(0.1)
    raise AssertionError("Fixture produced no acceptance report")


def verify_native(database):
    with sqlite3.connect(database) as db:
        scalar = lambda sql: db.execute(sql).fetchone()[0]
        assert scalar("SELECT count(*) FROM vehicles") == 4
        assert scalar("SELECT count(*) FROM service_history WHERE status='done'") == 2
        assert scalar("SELECT on_hand FROM stock_balance") == 2
        assert scalar("SELECT due_date FROM due_calendar") == "2028-02-29"
        assert scalar("SELECT count(*) FROM vehicle_capture_status WHERE physical_capture='UNVERIFIED'") == 4
        assert scalar("SELECT count(*) FROM operations WHERE id IN ('fixture-peer-service','fixture-peer-receipt')") == 2
        frames = [frame for (body,) in db.execute("SELECT body FROM can_chunks ORDER BY chunk_sequence")
                  for frame in json.loads(body)["frames"]]
        assert [(f.get("data"), f.get("kind")) for f in frames] == [
            ("00FF", None), ("000102030405060708090A0B", None), (None, "dropped"), (None, "disconnect")
        ]
        assert frames[1]["ts"] == "1800000000.030000012" and frames[1]["adapterMs"] == 777 and frames[2]["count"] == 3
        return scalar("SELECT count(*) FROM operations")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", type=Path, default=ROOT / "schedule-host")
    args = parser.parse_args()
    fixture = (ROOT / "apple" / "testflow.js").read_text()
    expected = {"vehicles": 4, "onHand": 2, "nextDue": "2028-02-29", "nextMiles": 1700,
                "serviceEntries": 2, "replicas": 2, "retries": 2, "rawFrames": 2, "rawMarkers": 2, "restored": True}
    with tempfile.TemporaryDirectory(prefix="schedule-local-fixture-") as path:
        work = Path(path)
        profile = work / "profile"
        profile.mkdir()
        database = work / "fixture.sqlite3"
        first_count = None
        for launch in range(2):
            with host(args.host.resolve(), work, database) as url:
                browser = Firefox(profile)
                try:
                    report = run_fixture(browser, url, fixture)
                finally:
                    browser.stop()
            assert all(report.get(k) == value for k, value in expected.items()), report
            assert report["resumed"] == bool(launch), report
            count = verify_native(database)
            assert count == report["operations"] and (launch == 0 or count == first_count)
            first_count = count
            print(f"PASS Linux launch {launch + 1}: Firefox report and native SQLite agree ({count} revisions)", flush=True)
    print("PASS two local launches with synthetic message handler and genuine C host")


if __name__ == "__main__":
    main()

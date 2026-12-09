#!/usr/bin/env python3
"""L6 HTTP contract smoke test against a running LineBalancer server (Specs §1, §13.8).

Usage:
    python tests/http_smoke.py --url https://localhost:8443 --insecure
"""

from __future__ import annotations

import argparse
import copy
import json
import ssl
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

DATA_DIR = Path(__file__).resolve().parent / "data"


class Client:
    def __init__(self, base_url: str, insecure: bool) -> None:
        self.base_url = base_url.rstrip("/")
        self.ctx = ssl.create_default_context()
        if insecure:
            self.ctx.check_hostname = False
            self.ctx.verify_mode = ssl.CERT_NONE

    def request(
        self,
        method: str,
        path: str,
        body: bytes | None = None,
        content_type: str | None = "application/json",
    ) -> tuple[int, dict | str]:
        headers = {}
        if body is not None and content_type is not None:
            headers["Content-Type"] = content_type
        req = urllib.request.Request(
            f"{self.base_url}{path}", data=body, headers=headers, method=method
        )
        try:
            with urllib.request.urlopen(req, context=self.ctx, timeout=30) as resp:
                raw = resp.read().decode("utf-8", errors="replace")
                return resp.status, _try_json(raw)
        except urllib.error.HTTPError as err:
            raw = err.read().decode("utf-8", errors="replace")
            return err.code, _try_json(raw)


def _try_json(raw: str) -> dict | str:
    try:
        return json.loads(raw)
    except json.JSONDecodeError:
        return raw


def check(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)


def wait_for_states(
    client: Client, targets: set[str], timeout_s: float = 60.0
) -> dict:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        code, body = client.request("GET", "/simulation")
        check(code == 200 and isinstance(body, dict), f"GET /simulation failed: {code} {body}")
        if body.get("state") in targets:
            return body
        time.sleep(0.05)
    raise AssertionError(f"Timed out waiting for states {targets}")


def run_smoke(client: Client) -> None:
    print("1. Checking idle state and 404 routes...")
    code, body = client.request("GET", "/simulation")
    check(code == 200 and body["state"] == "idle", f"Expected idle, got {code} {body}")

    code, body = client.request("GET", "/simulation/report")
    check(code == 404 and body.get("error") == "no_job", f"Expected 404 no_job, got {code} {body}")

    code, body = client.request("DELETE", "/simulation")
    check(code == 404 and body.get("error") == "no_job", f"Expected 404 no_job, got {code} {body}")

    print("2. Checking 415 unsupported_media_type and 413 payload_too_large...")
    code, body = client.request("POST", "/simulation", b"{}", content_type="text/plain")
    check(
        code == 415 and isinstance(body, dict) and body.get("error") == "unsupported_media_type",
        f"Expected 415 unsupported_media_type, got {code} {body}",
    )

    oversized = b'{"pad":"' + (b"a" * (2 * 1024 * 1024 + 64)) + b'"}'
    code, _ = client.request("POST", "/simulation", oversized)
    check(code == 413, f"Expected 413 for >2 MiB payload, got {code}")

    print("3. Checking all invalid fixtures (400 / 422)...")
    invalid_dir = DATA_DIR / "invalid"
    fixtures = sorted(
        p for p in invalid_dir.glob("*.json") if not p.name.endswith(".expect.json")
    )
    check(len(fixtures) >= 33, f"Expected >= 33 invalid fixtures, found {len(fixtures)}")
    for fixture in fixtures:
        expect = json.loads((invalid_dir / f"{fixture.stem}.expect.json").read_text("utf-8"))
        code, body = client.request("POST", "/simulation", fixture.read_bytes())
        check(
            code == expect["httpStatus"],
            f"{fixture.name}: expected HTTP {expect['httpStatus']}, got {code} {body}",
        )
        check(isinstance(body, dict) and "issues" in body, f"{fixture.name}: missing issues")
        for ei in expect["issues"]:
            found = any(
                i.get("code") == ei["code"] and i.get("path") == ei["path"]
                for i in body["issues"]
            )
            check(found, f"{fixture.name}: missing issue {ei}, got {body['issues'][:2]}")

    print("4. Checking 202 with warnings, 409 busy/not_finished, DELETE -> 410 cancelled...")
    warn_doc = json.loads((DATA_DIR / "valid" / "warnings_line.json").read_text("utf-8"))
    warn_exp = json.loads((DATA_DIR / "valid" / "warnings_line.expect.json").read_text("utf-8"))
    warn_doc["run"]["horizon"] = 1_500_000_000
    warn_doc["run"]["replications"] = 32
    code, body = client.request(
        "POST", "/simulation", json.dumps(warn_doc).encode("utf-8")
    )
    check(code == 202, f"Expected 202 for warnings_line, got {code} {body}")
    for ew in warn_exp["warnings"]:
        found = any(
            w.get("code") == ew["code"] and w.get("path") == ew["path"]
            for w in body.get("warnings", [])
        )
        check(found, f"Missing warning {ew} in 202 response: {body}")

    code, busy_body = client.request(
        "POST", "/simulation", json.dumps(warn_doc).encode("utf-8")
    )
    check(code == 409 and busy_body.get("error") == "busy", f"Expected 409 busy, got {code} {busy_body}")

    code, nf_body = client.request("GET", "/simulation/report")
    check(
        code == 409 and nf_body.get("error") == "not_finished",
        f"Expected 409 not_finished, got {code} {nf_body}",
    )

    code, _ = client.request("DELETE", "/simulation")
    check(code == 200, f"Expected 200 on DELETE, got {code}")
    wait_for_states(client, {"cancelled"})

    code, can_body = client.request("GET", "/simulation/report")
    check(
        code == 410 and can_body.get("error") == "cancelled",
        f"Expected 410 cancelled, got {code} {can_body}",
    )

    print("5. Checking completed sample line (summary, full, invalid detail)...")
    sample = json.loads((DATA_DIR / "valid" / "sample_line.json").read_text("utf-8"))
    short_sample = copy.deepcopy(sample)
    short_sample["run"]["horizon"] = 3_153_600
    short_sample["run"]["warmup"] = 63_072
    short_sample["run"]["replications"] = 4
    code, body = client.request(
        "POST", "/simulation", json.dumps(short_sample).encode("utf-8")
    )
    check(code == 202, f"Expected 202 for sample_line, got {code} {body}")
    wait_for_states(client, {"completed"})

    code, bad_det = client.request("GET", "/simulation/report?detail=bogus")
    check(
        code == 400 and bad_det.get("error") == "bad_request",
        f"Expected 400 bad_request for bad detail, got {code} {bad_det}",
    )

    code, summary = client.request("GET", "/simulation/report")
    check(code == 200 and summary.get("reportVersion") == 1, f"Bad summary: {code}")
    check(summary.get("status") == "ok", f"Unexpected summary status: {summary.get('status')}")
    check("series" not in summary and "replications" not in summary, "Summary leaked full fields")

    code, full = client.request("GET", "/simulation/report?detail=full")
    check(code == 200 and full.get("reportVersion") == 1, f"Bad full report: {code}")
    check(len(full["series"]["matrices"]) == 6, "Expected 6 heatmap matrices in full report")
    check(len(full["replications"]["finished"]) == 4, "Expected 4 replication counts")

    print("ALL HTTP SMOKE CHECKS PASSED.")


def main() -> int:
    parser = argparse.ArgumentParser(description="LineBalancer L6 HTTP smoke test")
    parser.add_argument("--url", default="https://localhost:8443", help="Base server URL")
    parser.add_argument(
        "--insecure",
        action="store_true",
        default=True,
        help="Skip TLS certificate verification (default: on for self-signed dev cert)",
    )
    parser.add_argument(
        "--verify-tls",
        action="store_false",
        dest="insecure",
        help="Verify TLS certificate",
    )
    args = parser.parse_args()
    try:
        run_smoke(Client(args.url, args.insecure))
    except Exception as exc:
        print(f"SMOKE TEST FAILED: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

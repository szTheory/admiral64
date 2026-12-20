#!/bin/sh
# Create the admiral64 release App through GitHub's App Manifest flow, then
# store its client ID and private key as the repository variable and secret.
# The browser steps are the two clicks GitHub requires: create and install.
#
# Usage: tools/setup-release-app.sh
set -eu
LC_ALL=C
export LC_ALL

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
cd "$PROJECT_ROOT"

fail() {
  printf 'setup-release-app: %s\n' "$*" >&2
  exit 1
}

command -v gh >/dev/null 2>&1 || fail 'gh is required'
command -v python3 >/dev/null 2>&1 || fail 'python3 is required'
command -v open >/dev/null 2>&1 || fail 'open is required (macOS)'
gh auth status >/dev/null 2>&1 || fail 'gh is not authenticated'
repo=$(gh repo view --json nameWithOwner --jq .nameWithOwner) ||
  fail 'could not read the repository'

port=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()')
state=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
app_name="admiral64-release-$(python3 -c 'import secrets; print(secrets.token_hex(3))')"

work=$(mktemp -d "${TMPDIR:-/tmp}/a64-release-app.XXXXXX")
cleanup() { rm -rf "$work"; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

cat > "$work/server.py" <<'PY'
import html
import json
import os
import secrets
import subprocess
import sys
import threading
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(os.environ["PORT"])
STATE = os.environ["STATE"]
REPO = os.environ["REPO"]
APP_NAME = os.environ["APP_NAME"]
CONFIG_DIR = os.path.expanduser("~/.config/admiral64")
KEY_PATH = os.path.join(CONFIG_DIR, "release-app.pem")

manifest = {
    "name": APP_NAME,
    "url": f"https://github.com/{REPO}",
    "redirect_url": f"http://127.0.0.1:{PORT}/callback",
    "public": False,
    "default_permissions": {
        "contents": "write",
        "pull_requests": "write",
        "issues": "write",
        "metadata": "read",
    },
    "default_events": [],
}

FORM = """<!doctype html>
<meta charset="utf-8">
<title>Create the admiral64 release App</title>
<body style="font-family: system-ui, sans-serif; max-width: 42rem; margin: 3rem auto; line-height: 1.5">
<h1>Create the admiral64 release App</h1>
<p>Click the button and approve the App. GitHub returns here automatically.
The App gets contents, pull-requests and issues write on this account only.</p>
<form action="https://github.com/settings/apps/new?state={state}" method="post">
  <input type="hidden" name="manifest" value="{manifest}">
  <button type="submit" style="font-size: 1rem; padding: 0.6rem 1rem">Create GitHub App</button>
</form>
<p style="color: #555">App name: <code>{name}</code></p>
</body>
"""


def run_gh(args, stdin=None):
    return subprocess.run(
        ["gh", *args],
        input=stdin,
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def send_page(self, status, body):
        data = body.encode()
        self.send_response(status)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path == "/":
            self.send_page(
                200,
                FORM.format(
                    state=html.escape(STATE, quote=True),
                    manifest=html.escape(json.dumps(manifest), quote=True),
                    name=html.escape(APP_NAME),
                ),
            )
            return
        if parsed.path != "/callback":
            self.send_page(404, "<p>Not found.</p>")
            return

        query = urllib.parse.parse_qs(parsed.query)
        if query.get("state", [""])[0] != STATE:
            self.send_page(400, "<p>The state did not match. Start again.</p>")
            return
        code = query.get("code", [""])[0]
        if not code:
            self.send_page(400, "<p>GitHub returned no code.</p>")
            return

        token = subprocess.check_output(["gh", "auth", "token"]).decode().strip()
        request = urllib.request.Request(
            f"https://api.github.com/app-manifests/{code}/conversions",
            method="POST",
            headers={
                "Accept": "application/vnd.github+json",
                "Authorization": f"Bearer {token}",
                "X-GitHub-Api-Version": "2022-11-28",
                "User-Agent": "admiral64-release-app-setup",
            },
        )
        try:
            with urllib.request.urlopen(request) as response:
                app = json.load(response)
        except Exception as error:  # noqa: BLE001 - surface the API error
            self.send_page(502, f"<p>Could not create the App: {html.escape(str(error))}</p>")
            threading.Thread(target=self.server.shutdown, daemon=True).start()
            return

        os.makedirs(CONFIG_DIR, mode=0o700, exist_ok=True)
        with open(KEY_PATH, "w", encoding="utf-8") as handle:
            handle.write(app["pem"])
        os.chmod(KEY_PATH, 0o600)

        try:
            run_gh(["variable", "set", "RELEASE_APP_CLIENT_ID", "--repo", REPO,
                    "--body", app["client_id"]])
            run_gh(["secret", "set", "RELEASE_APP_PRIVATE_KEY", "--repo", REPO],
                   stdin=app["pem"].encode())
        except subprocess.CalledProcessError as error:
            self.send_page(
                502,
                "<p>The App was created, but storing its credentials failed: "
                f"{html.escape(error.stderr.decode())}</p>",
            )
            threading.Thread(target=self.server.shutdown, daemon=True).start()
            return

        install_url = f"https://github.com/apps/{app['slug']}/installations/new"
        print(f"setup-release-app: created {app['slug']}")
        print(f"setup-release-app: client ID stored; private key at {KEY_PATH}")
        print(f"setup-release-app: install it at {install_url}")
        self.send_page(
            200,
            "<h1>App created</h1>"
            "<p>The client ID and private key are stored in the repository.</p>"
            f"<p><a href=\"{html.escape(install_url)}\">Install the App on {html.escape(REPO)}</a>, "
            "choose <strong>Only select repositories</strong> and pick this repository.</p>"
            "<p>Then return to the terminal.</p>",
        )
        threading.Thread(target=self.server.shutdown, daemon=True).start()


server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
print(f"setup-release-app: open http://127.0.0.1:{PORT}/", flush=True)
server.serve_forever()
PY

PORT=$port STATE=$state REPO=$repo APP_NAME=$app_name python3 "$work/server.py" &
server_pid=$!

sleep 1
open "http://127.0.0.1:$port/" 2>/dev/null || true
wait "$server_pid" || fail 'the App setup server failed'

printf '%s\n' \
  '' \
  'Next:' \
  "  1. Install the App on $repo from the page the browser opened." \
  '  2. Uncomment the push trigger in .github/workflows/release-please.yml.' \
  '  3. Run the release-please workflow to prove it.'

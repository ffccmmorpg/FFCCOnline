"""The game has a version of its own, and names the server version it plays on. A server only lets in games made for its version.
So a server may only be updated once a game for it can be downloaded; otherwise nobody could join.

    check_release.py              the game in this folder is made for the server in this folder
    check_release.py v0.3.1       ... and this is the game's version (the workflow asks this before it builds a release)
    check_release.py --deploy     ... and the latest published release has a game for this server, and holds exactly this server
"""
import json, pathlib, re, subprocess, sys, urllib.error, urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
LATEST = "https://api.github.com/repos/ffccmmorpg/FFCCOnline/releases/latest"      # never a draft or a pre-release
CLIENT = "runtime/src/hle/ffcc/online/online_client.h"
WANTS = r'kServerVersion = "([\d.]+)"'
FILES = ["server/caravan_server.py", "server/admin_web.py", "server/admin.html", "server/public_web.py", "server/public.html"]


def fail(why):
    sys.exit("NO: " + why)


def read(path, pattern):
    found = re.search(pattern, (ROOT / path).read_text(encoding="utf-8"), re.M)
    return found.group(1) if found else fail(f"{path} names no version.")


def git(*args):
    return subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True)


def latest():
    try:
        with urllib.request.urlopen(urllib.request.Request(LATEST, headers={"User-Agent": "check-release"}), timeout=20) as r:
            return json.load(r)
    except urllib.error.HTTPError as e:
        if e.code == 404:
            fail("there is no published release.")
        fail(f"GitHub answered {e.code}; try again later.")
    except OSError as e:
        fail(f"GitHub cannot be reached ({e}).")


def main(args):
    server = read("server/caravan_server.py", r'^VERSION = "([\d.]+)"')
    game = read(CLIENT, r'kVersion = "([\d.]+)"')
    wants = read(CLIENT, WANTS)
    if server != wants:
        fail(f"the server is version {server}, and the game is made for servers of version {wants}.")
    if args and args[0] != "--deploy" and args[0] != "v" + game:
        fail(f"the tag is {args[0]}, but the game is version {game}.")
    if args and args[0] == "--deploy":
        release = latest()
        tag = str(release.get("tag_name"))
        download = f"FFCCOnline-{tag[1:]}-Windows-x64.zip"
        if not any(a["name"] == download and a.get("state") == "uploaded" for a in release.get("assets", [])):
            fail(f"{tag} has no {download} yet.")
        if git("rev-parse", "-q", "--verify", f"refs/tags/{tag}").returncode:
            fail(f"the tag {tag} is not here. Fetch it: git fetch origin tag {tag}")
        released = re.search(WANTS, git("show", f"{tag}:{CLIENT}").stdout)
        if not released or released.group(1) != server:
            fail(f"the latest published release is {tag}, and its game is not made for servers of version {server}. Publish one that is first.")
        changed = git("diff", "--name-only", tag, "--", *FILES).stdout.split()
        if changed:
            fail(f"these files differ from {tag}: {', '.join(changed)}. They need a new release first.")
        print(f"yes: server version {server}, as in {tag}")
        return
    print(f"yes: game version {game}, for servers of version {server}")


if __name__ == "__main__":
    main(sys.argv[1:])

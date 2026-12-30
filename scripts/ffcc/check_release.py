"""Game and server carry the same version, and a server only lets in games of its own version. So a server may only be updated
once the release it belongs to can be downloaded; otherwise nobody could join.

    check_release.py              the game and the server in this folder have the same version
    check_release.py v0.3.0       ... and it is this one (the workflow asks this before it builds a release)
    check_release.py --deploy     ... and its release is published, is the latest, and holds exactly this server
"""
import json, pathlib, re, subprocess, sys, urllib.error, urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
SETUP = "CrystalChroniclesPC-Setup.exe"
LATEST = "https://api.github.com/repos/ffccmmorpg/FFCCOnline/releases/latest"      # never a draft or a pre-release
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
    game = read("runtime/src/hle/ffcc/online/online_client.h", r'kVersion = "([\d.]+)"')
    if server != game:
        fail(f"the server is version {server} and the game is version {game}.")
    if args and args[0] != "--deploy" and args[0] != "v" + server:
        fail(f"the tag is {args[0]}, but the game and the server are version {server}.")
    if args and args[0] == "--deploy":
        tag, release = "v" + server, latest()
        if release.get("tag_name") != tag:
            fail(f"the latest published release is {release.get('tag_name')}, and this server is for {tag}. Publish that first.")
        if not any(a["name"] == SETUP and a.get("state") == "uploaded" for a in release.get("assets", [])):
            fail(f"{tag} has no {SETUP} yet.")
        if git("rev-parse", "-q", "--verify", f"refs/tags/{tag}").returncode:
            fail(f"the tag {tag} is not here. Fetch it: git fetch origin tag {tag}")
        changed = git("diff", "--name-only", tag, "--", *FILES).stdout.split()
        if changed:
            fail(f"these files differ from {tag}: {', '.join(changed)}. They need a new release first.")
    print(f"yes: version {server}")


if __name__ == "__main__":
    main(sys.argv[1:])

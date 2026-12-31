"""py follow.py <run> [seconds]: for whoever watches a run while it goes on. Waits until there is something new to look at
(an alarm at once, otherwise a few pictures), tells it in short, and remembers how far it got. Call it until it says THE RUN
IS OVER. It changes nothing in the run; to end one that makes no sense any more: py play.py <run> --stop"""
import json, sys, time

import games

LOUD = "alarm scene level down up host left joined friend gate prizes probe options chest exit".split()


def main():
    run, patience = games.RUNS / sys.argv[1], float(sys.argv[2]) if len(sys.argv) > 2 else 45
    for _ in range(60):                                      # it may just be starting
        if (run / "pid").exists():
            break
        time.sleep(0.5)
    else:
        raise SystemExit("there is no such run: %s" % run)
    pid = int((run / "pid").read_text())
    place = run / "follow.json"
    at = json.loads(place.read_text()) if place.exists() else dict(events=0, shots=0)
    until, news, over = time.monotonic() + patience, {}, False
    while True:
        gone = not games.image(pid)                          # asked first: the summary is the runner's last word
        over = (run / "summary.json").exists() or gone
        for name in at:
            f = run / (name + ".jsonl")
            lines = f.read_text().split("\n")[:-1] if f.exists() else []
            news[name] = [json.loads(x) for x in lines[at[name]:]]
        alarms = [e for e in news["events"] if e["what"] == "alarm"]
        if over or len(news["shots"]) >= 8 or time.monotonic() > until or alarms and time.monotonic() - until + patience > 4:
            break
        time.sleep(0.5)
    place.write_text(json.dumps({name: at[name] + len(news[name]) for name in at}))
    for e in alarms:
        print("ALARM %.1fs %s: %s" % (e["t"], e["pc"], json.dumps({k: v for k, v in e.items() if k not in ("t", "pc", "what")})[:400]))
    for e in [e for e in news["events"] if e["what"] in LOUD and e["what"] != "alarm"][-40:]:
        print("%.1fs %s frame %s %s %s" % (e["t"], e["pc"], e["frame"], e["what"], json.dumps({k: v for k, v in e.items() if k not in ("t", "pc", "what", "frame")})[:160]))
    rest = {}
    for e in news["events"]:
        if e["what"] not in LOUD:
            rest[e["what"]] = rest.get(e["what"], 0) + 1
    print("also:", ", ".join("%s x%d" % kv for kv in rest.items()) or "nothing")
    for s in news["shots"]:
        print("picture %04d %.1fs %s | %s" % (s["shot"], s["t"], " ".join("%s=%s/%s-%s.png" % (pc, pc, "%04d" % s["shot"], pc) for pc in s["pcs"]), " | ".join(s["why"])[:200]))
    states = run / "states.jsonl"
    if news["shots"] and states.exists():
        import evidence
        for line in evidence.short(json.loads(states.read_text().split("\n")[:-1][-1])):
            print("last:", line)
    print("pictures are in", run)
    if over:
        if not (run / "summary.json").exists():
            return print("THE RUN IS OVER: its runner has died without a summary. Report that; what it was writing last is in the files")
        s = json.loads((run / "summary.json").read_text())
        print("THE RUN IS OVER:", s["ended"], "after", s["seconds"], "s;", len(s["alarms"]), "alarms")


if __name__ == "__main__":
    main()

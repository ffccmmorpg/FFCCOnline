"""From the title to the level, by looking at the page and pressing what a player would press. No fixed waits."""
from link import *

CLOSED, MODE, SERVERS, CARAVANS, OPEN_CARAVANS, NEW_CARAVAN, CHARACTERS, NEW_CHARACTER, CAMP, COMPANION, OPTIONS = range(11)
PAGES = "closed mode servers caravans open-caravans new-caravan characters new-character camp companion options".split()
MOOGLE_ROW, CIRCLE_ROW = 3, 4


class Menus:
    def __init__(self, link, log, want=None, ready=lambda: True, may_join=lambda: True):
        self.may_join, self.server = may_join, "127.0.0.1"
        self.k, self.log, self.want, self.ready, self.optioned = link, log, want or {}, ready, False

    def to(self, cursor, wanted, count, back=UP, on=DOWN):
        down = (wanted - cursor) % count
        self.k.press(on if down <= count - down else back)

    def step(self):
        """One key at most; True while there is a menu."""
        k = self.k
        s = k.read()
        m = s["menu"]
        page = m["page"]
        if m.get("busy"):
            k.wait(1)
        elif "dialog" in m:
            self.log("dialog", text=m["dialog"], question=m["question"])
            wanted = 1 if "opening" in m["dialog"] or "farewell" in m["dialog"] or "Remove" in m["dialog"] else 0      # nobody watches the opening again
            if m["question"] and m["choice"] != wanted:
                k.press(RIGHT)
            else:
                k.press(A)
        elif page == MODE:
            k.press(A) if m["cursor"] == 1 else k.press(DOWN)
        elif page == SERVERS:
            if m["cursor"] < m["count"] and m["rows"][m["cursor"]].startswith(self.server):
                k.press(A) if m["rows"][m["cursor"]].endswith(" online") else k.wait(3)
            else:
                k.press(DOWN)
        elif page == CARAVANS:
            wanted = 0 if m["count"] else 1                 # ours; without one, those who are open to all
            k.press(A) if m["cursor"] == wanted else self.to(m["cursor"], wanted, m["count"] + 2)
        elif page == OPEN_CARAVANS:
            k.press(A) if m["count"] else k.wait(5)
        elif page == CHARACTERS:
            k.press(A) if m["cursor"] == 0 else k.press(LEFT)
        elif page == CAMP:
            self.camp(s, m)
        elif page == OPTIONS:
            self.options(m)
        elif page == CLOSED:
            return False
        else:
            k.press(B)
        return True

    def camp(self, s, m):
        k = self.k
        if m["setout"] and self.want and not self.optioned:
            k.press(Y)
        elif m["join"] and not self.may_join():
            k.wait(5)
        elif m["join"]:
            k.press(A) if m["cursor"] == 0 or not m["setout"] else k.press(UP)
        elif m["setout"] and self.ready():
            k.press(A)
        else:
            k.wait(5)

    def options(self, m):
        """want: {row: value}, for example {3: "Fast", 4: "150 %"}. A guest finds that the page does not let them."""
        k = self.k
        for row, value in self.want.items():
            if m["rows"][row].replace(" ", "") == value.replace(" ", ""):
                continue
            k.press(RIGHT) if m["cursor"] == row else k.press(DOWN)
            return
        self.optioned = True
        self.log("options", rows=m["rows"])
        k.press(B)

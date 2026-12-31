"""The bot's eyes and hands: the shared memory that a game started with WIICOMPILED_BOT=<name> opens (online_bot.cpp).

Reading shows what the game is doing. Writing reaches the controllers and nothing else, so a bot can only do what a
player can. All waiting is counted in the game's own frames: a faster game makes the whole bot faster.
"""
import json, mmap, struct, time

LEFT, RIGHT, DOWN, UP, Z, R, L, A, B, X, Y, START = 1, 2, 4, 8, 0x10, 0x20, 0x40, 0x100, 0x200, 0x400, 0x800, 0x1000
NAMES = {LEFT: "left", RIGHT: "right", DOWN: "down", UP: "up", Z: "Z", R: "R", L: "L", A: "A", B: "B", X: "X", Y: "Y", START: "START"}
SEEN, PADS, LOOK_AGAIN, PACE, GROUND, BOOK, ALL = 0, 0x20000, 0x20040, 0x20044, 0x21000, 0x140000, 0x180000
RATE = 25                                      # game frames in a second of the game (PAL)


class GameGone(Exception):
    pass


def names(buttons):
    return "+".join(n for b, n in NAMES.items() if buttons & b) or "-"


class Link:
    def __init__(self, name, alive=lambda: True, port=0, hands=True):
        self.memory = mmap.mmap(-1, ALL, tagname="Local\\ffcc-bot-" + name)
        self.alive, self.port, self.s, self.held, self.each, self.again = alive, port, {}, 0, [], 0
        self.joint, self.timing = [], 12       # the joint spells; the frame of a swing from which the next one connects
        self.pressed = []                      # (frame, buttons): the last ones, for reports
        self.seen_at = time.monotonic()
        if hands:
            self.hold(0)

    def _text(self, at):
        for _ in range(200):
            turn, size = struct.unpack_from("<II", self.memory, at)
            if turn and not turn & 1:
                data = self.memory[at + 8:at + 8 + size]
                if struct.unpack_from("<I", self.memory, at)[0] == turn:
                    return turn, data
            time.sleep(0.0005)
        return 0, b""

    def read(self):
        turn, data = self._text(SEEN)
        if data:
            s = json.loads(data)
            if s["frame"] != self.s.get("frame"):
                self.seen_at = time.monotonic()
                self.s = s
        return self.s

    def ground(self):
        turn, data = self._text(GROUND)
        return turn, json.loads(data) if data else None

    def book(self):
        _, data = self._text(BOOK)
        return json.loads(data) if data else None

    def look_again(self):                      # the ground may have changed: a gate has opened
        self.again += 1
        struct.pack_into("<I", self.memory, LOOK_AGAIN, self.again)

    # ---- hands
    def hold(self, buttons):
        if buttons and buttons != self.held:
            self.pressed = self.pressed[-39:] + [(self.s.get("frame", 0), buttons)]
        self.held = buttons
        struct.pack_into("<Q", self.memory, PADS + self.port * 8, 1 | buttons << 32)

    def let_go(self):                          # the controller is nobody's again
        struct.pack_into("<Q", self.memory, PADS + self.port * 8, 0)

    def pace(self, speed):                     # 1 to 8 times as fast as real, from now on
        struct.pack_into("<I", self.memory, PACE, speed)

    # ---- time
    def frame(self):
        """The next game frame. Everybody who wants to see every frame is called from here."""
        before = self.s.get("frame", 0)
        while True:
            s = self.read()
            if s.get("frame", 0) != before:
                for f in self.each:
                    f(s)
                return s
            if not self.alive():
                raise GameGone()
            time.sleep(0.001)

    def wait(self, frames, until=None):
        for _ in range(max(1, int(frames))):
            s = self.frame()
            if until and until(s):
                return True
        return not until

    def press(self, buttons, held=2, after=2):
        self.hold(buttons)
        self.wait(held)
        self.hold(0)
        self.wait(after)

"""Plays cloudfarm in a fake terminal: types words, buys, shoos the cow, saves."""
import os, pty, re, select, signal, subprocess, sys, tempfile, time
import pyte

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.path.join(HERE, "..", "cloudfarm")
COLS, ROWS = 100, 30

def start(tmp, ini):
    ini_path = os.path.join(tmp, "test.ini")
    open(ini_path, "w").write(ini)
    env = dict(os.environ, TERM="xterm-color", LANG="C.UTF-8", LC_ALL="C.UTF-8",
               CLOUDFARM_INI=ini_path, CLOUDFARM_SAVE=os.path.join(tmp, "s.sav"),
               CLOUDFARM_SEED="7", COLUMNS=str(COLS), LINES=str(ROWS))
    pid, fd = pty.fork()
    if pid == 0:
        os.execve(BIN, [BIN], env)
    import fcntl, struct, termios
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", ROWS, COLS, 0, 0))
    os.kill(pid, signal.SIGWINCH)
    screen = pyte.Screen(COLS, ROWS)
    stream = pyte.ByteStream(screen)
    return pid, fd, screen, stream

def pump(fd, stream, secs):
    end = time.time() + secs
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.02)
        if r:
            try: stream.feed(os.read(fd, 65536))
            except OSError: return

def text(screen): return "\n".join(screen.display)

def clouds(screen):
    m = re.search(r"☁ ([\d.]+k?)", screen.display[0])
    return float(m.group(1).rstrip("k")) if m else -1

WORDS = None
def words_on(screen):
    global WORDS
    if WORDS is None:
        src = open(os.path.join(HERE, "..", "src", "words.h")).read()
        WORDS = set(re.findall(r'"([a-z]+)"', src.split("SHOOS")[0]))
    found = []
    for y, line in enumerate(screen.display[1:-6], 1):
        for w in re.findall(r"[a-z]+", line):
            if w in WORDS: found.append(w)
    return found

def typ(fd, stream, s):
    for c in s:
        os.write(fd, c.encode()); pump(fd, stream, 0.03)

fails = 0
def check(cond, what):
    global fails
    print(("ok   " if cond else "FAIL ") + what)
    if not cond: fails += 1

with tempfile.TemporaryDirectory() as tmp:
    ini = "spawn_every = 0.4\nword_life = 30\ncow_first_delay = 3\ncow_speed = 3\nwilt_secs = 2\n"
    pid, fd, screen, stream = start(tmp, ini)
    pump(fd, stream, 1.5)
    check("☁" in screen.display[0], "top line shows clouds")
    typed = 0
    deadline = time.time() + 12
    while time.time() < deadline and clouds(screen) < 40:
        ws = words_on(screen)
        if ws:
            typ(fd, stream, ws[0]); typed += 1
        # shoo the cow when it talks
        for sh in ["not today", "go home", "bad cow", "back off", "moo off", "scram", "shoo", "nope"]:
            if "< " + sh + " >" in text(screen):
                typ(fd, stream, sh)
                break
        pump(fd, stream, 0.1)
    check(clouds(screen) >= 40, f"typed {typed} words, clouds {clouds(screen)}")
    check("kettle" in screen.display[-3] + screen.display[-4] + screen.display[-2], "kettle shows up in the shop")
    typ(fd, stream, "kettle")
    pump(fd, stream, 0.3)
    check("bought a kettle" in text(screen), "bought a kettle")
    check("/s" in screen.display[0], "passive rate shown")
    # a typo doesn't go in
    typ(fd, stream, "qqq")
    pump(fd, stream, 0.1)
    check(not re.search(r"> ?q", screen.display[-1]), "typo letters are rejected")
    print("\n".join(screen.display))
    os.kill(pid, signal.SIGINT)
    pump(fd, stream, 0.5)
    os.waitpid(pid, 0)
    sav = open(os.path.join(tmp, "s.sav")).read()
    check("item kettle 1" in sav, "save has the kettle")

    # the cow eats the corn when nobody shoos it
    ini2 = "spawn_every = 99\ncow_first_delay = 0\ncow_speed = 60\neat_secs = 0.3\nwilt_secs = 5\n"
    os.remove(os.path.join(tmp, "s.sav"))
    pid, fd, screen, stream = start(tmp, ini2)
    pump(fd, stream, 3)
    check("regrows in" in text(screen), "the cow ate the corn")
    os.kill(pid, signal.SIGINT); pump(fd, stream, 0.3); os.waitpid(pid, 0)

print("all ok" if not fails else f"{fails} failed")
sys.exit(1 if fails else 0)

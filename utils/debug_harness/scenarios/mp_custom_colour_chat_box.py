"""
The chat box shows the chat of a company with a custom (RGB) colour in that colour, taken from the game's palette:
client1 gives its company several custom colours and chats, and client2 (preset colour) reads the colour of the line
in its chat box and looks for it in a screenshot. Colours which are too dark to read on the dark chat box are shown in
a lighter shade, and black, which has no bright shade at all, in its lightest shade, a grey. The console keeps using
preset colours, so the dedicated server has to survive every message.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (BLACK, SMALL_MAP, chat_box_line, check_alive, check_connected, company_of, console, nearest_palette_colour,  # noqa: E402
                           palette_colour,
                           read_png, set_custom_colour, wait_message)

READABLE = 128  # MIN_CHAT_TEXT_BRIGHTNESS in src/custom_colour.cpp: the brightest channel of readable chat text
# The chat box is in the lower left corner of the screen; only that part of a screenshot is searched for text pixels.
CHAT_AREA = (0.0, 0.6, 0.45, 1.0)


def dominant(channel: int, margin: int = 40):
    """The channel is clearly the strongest one of the colour."""
    return lambda rgb: all(rgb[channel] >= v + margin for i, v in enumerate(rgb) if i != channel)


# label: (custom colour, what the colour of the chat line has to be like, description of that, least brightness)
COLOURS = {
    "lime": (nearest_palette_colour(0, 230, 0), dominant(1), "green", READABLE),
    "red": (nearest_palette_colour(255, 0, 0), dominant(0), "red", READABLE),
    "blue": (nearest_palette_colour(0, 0, 255), dominant(2), "blue", READABLE),
    "white": (nearest_palette_colour(255, 255, 255), lambda rgb: min(rgb) >= 200, "white", READABLE),
    # Too dark as it is (0, 24, 108): a lighter colour of the same palette run is used.
    "navy": (palette_colour(144), lambda rgb: rgb[2] > rgb[0] and rgb[2] > rgb[1], "a lighter blue", READABLE),
    # The darkest grey of the palette, nearly black: a lighter grey of the same palette run is used.
    "black": (BLACK, lambda rgb: max(rgb) - min(rgb) <= 24, "a grey", READABLE),
}


def pixels_of(ctx, b, label: str, rgb: tuple) -> int:
    """Number of pixels of exactly this colour in the chat box area of a new screenshot."""
    b.wait_frames(3)
    width, height, pixels = read_png(ctx.screenshot(b, label))
    x0, y0, x1, y1 = (int(CHAT_AREA[0] * width), int(CHAT_AREA[1] * height), int(CHAT_AREA[2] * width), int(CHAT_AREA[3] * height))
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if pixels[y * width + x] == rgb)


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config=SMALL_MAP)
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    company_of(c1), company_of(c2)

    def say(sender, sender_name: str, text: str, what: str) -> dict:
        """Public chat; returns the line in the chat box of both clients after checking that they agree."""
        mark = server.last_log_seq()
        console(ctx, sender, sender_name, f'say "{text}"')
        wait_message(ctx, server, "server", text, mark, what)
        lines = {name: chat_box_line(b, text) for name, b in (("client1", c1), ("client2", c2))}
        check_alive(ctx, cluster.instances, what, settle=1.0)
        for name, b in (("client1", c1), ("client2", c2)):
            check_connected(ctx, b, name, what)
            ctx.check(lines[name] is not None, f"{what}: the chat box of {name} shows the message")
            ctx.check(lines[name]["palette"], f"{what}: {name} draws the line in a company colour ({lines[name]})")
        ctx.check_eq(lines["client1"]["rgb"], lines["client2"]["rgb"], f"{what}: sender and receiver show the same colour")
        return lines["client2"]

    # Control: preset colours. The two companies have different preset colours, and so have their chat lines.
    preset1 = say(c1, "client1", "preset chat of company one", "preset colour chat of client1")["rgb"]
    preset2 = say(c2, "client2", "preset chat of company two", "preset colour chat of client2")["rgb"]
    ctx.check(preset1 != preset2, f"control: the chat lines of two preset colour companies differ in colour ({preset1}, {preset2})")
    for rgb in (preset1, preset2):
        ctx.check(max(rgb) >= READABLE, f"control: a preset colour chat line is readable ({rgb})")

    seen = {}
    for label, (colour, fits, description, brightness) in COLOURS.items():
        set_custom_colour(ctx, c1, colour, f"{label} company")
        server.wait_ticks(10, timeout_ms=10000)
        text = f"chat from the {label} company"
        before = None
        if label == "lime":
            before = pixels_of(ctx, c2, "before_lime_chat", say(c1, "client1", "lime colour probe", "lime probe")["rgb"])
        rgb = say(c1, "client1", text, f"{label} chat")["rgb"]
        seen[label] = rgb
        ctx.check(fits(rgb), f"{label} chat: the chat line is {description} ({rgb})")
        ctx.check(max(rgb) >= brightness, f"{label} chat: the chat line is bright enough for the dark chat box ({rgb}, at least {brightness})")
        if before is not None:
            # The colour is really what is drawn: one more line of it adds pixels of exactly that colour.
            after = pixels_of(ctx, c2, "after_lime_chat", rgb)
            ctx.check(after >= before + 20, f"lime chat: the screen of client2 has more pixels of {rgb} in the chat box ({before} -> {after})")

    ctx.check(len({seen[k] for k in ("lime", "red", "blue", "white")}) == 4,
              f"the custom colours give different chat colours ({seen})")
    ctx.check(seen["lime"] != preset1 and seen["red"] != preset1, "a custom colour chat line is not drawn in the company's old preset colour")

    # The other company's lines are not affected, and a company which goes back to a preset colour gets it back.
    ctx.check_eq(say(c2, "client2", "preset chat of company two again", "preset colour chat again")["rgb"], preset2,
                 "the preset colour company keeps its chat colour")
    for primary in (True, False):
        res = c1.docmd("SetCompanyColour", 0, 0, primary, 4, 0)  # Colours::Red, no custom colour
        ctx.check(res["success"], f"company one back to a preset colour ({res.get('error')})")
    server.wait_ticks(10, timeout_ms=10000)
    back = say(c1, "client1", "chat after going back to a preset", "chat after going back to a preset colour")
    ctx.check(dominant(0)(back["rgb"]), f"after going back to preset red the chat line is red ({back['rgb']})")

    server.wait_ticks(150, timeout_ms=30000)
    check_alive(ctx, cluster.instances, "150 ticks later")
    ctx.screenshot(c2, "client2_chat_box")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))

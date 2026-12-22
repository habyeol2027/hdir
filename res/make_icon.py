# Makes res/hdir.ico from res/hdir.svg. Needs Python with Pillow, and Google Chrome or Microsoft Edge to draw the SVG.
# Usage: python res/make_icon.py
import os, subprocess, sys, tempfile
from PIL import Image

here = os.path.dirname(os.path.abspath(__file__))
# Chrome first: Edge's headless mode stopped writing screenshots on some computers.
browsers = [r"C:\Program Files\Google\Chrome\Application\chrome.exe",
            r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
            r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"]
big = 1024
sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]

with tempfile.TemporaryDirectory() as tmp:
    page = os.path.join(tmp, "icon.html")
    svg = open(os.path.join(here, "hdir.svg"), encoding="utf-8").read()
    svg = svg.replace('width="64" height="64"', f'width="{big}" height="{big}"')
    with open(page, "w", encoding="utf-8") as f:
        f.write(f'<!DOCTYPE html><html><body style="margin:0;background:transparent">{svg}</body></html>')
    png = os.path.join(tmp, "icon.png")
    for browser in browsers:
        if not os.path.exists(browser):
            continue
        subprocess.run([browser, "--headless", "--disable-gpu", "--hide-scrollbars", "--default-background-color=00000000",
                        "--user-data-dir=" + os.path.join(tmp, "profile"),
                        f"--window-size={big},{big}", f"--screenshot={png}", "file:///" + page.replace("\\", "/")],
                       capture_output=True)
        if os.path.exists(png):
            break
    else:
        sys.exit("no browser could draw the SVG")
    image = Image.open(png).convert("RGBA").crop((0, 0, big, big))
    if image.getpixel((0, 0))[3] != 0:
        sys.exit("the background is not transparent")
    images = [image.resize((s, s), Image.LANCZOS) for s in sizes]
    images[-1].save(os.path.join(here, "hdir.ico"), sizes=[(s, s) for s in sizes], append_images=images[:-1])
print("res/hdir.ico:", ", ".join(map(str, sizes)))

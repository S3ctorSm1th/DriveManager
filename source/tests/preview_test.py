#!/usr/bin/env python3
"""Exercise the offline desktop preview using Chromium and Playwright."""
import argparse
import json
import re
from pathlib import Path
from tempfile import TemporaryDirectory

from playwright.sync_api import expect, sync_playwright

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("preview", type=Path)
parser.add_argument("--screenshots", type=Path)
parser.add_argument("--chromium", default="/usr/bin/chromium")
args = parser.parse_args()
if args.screenshots:
    args.screenshots.mkdir(parents=True, exist_ok=True)

errors = []
remote = []
with sync_playwright() as playwright:
    browser = playwright.chromium.launch(executable_path=args.chromium, args=["--no-sandbox"])
    page = browser.new_page(viewport={"width": 1440, "height": 900}, device_scale_factor=1, offline=True)
    page.on("pageerror", lambda error: errors.append(str(error)))
    page.on("request", lambda request: remote.append(request.url) if request.url.startswith(("http:", "https:")) else None)
    page.set_content(args.preview.read_text(encoding="utf-8"))
    page.evaluate("document.fonts.ready")
    expect(page.get_by_role("heading", name="Dashboard", exact=True)).to_be_visible()
    expect(page.get_by_text("Sample data", exact=True)).to_be_visible()
    expect(page.get_by_role("heading", name="Seagate Backup Plus")).to_be_visible()
    assert page.locator(".hero-art").evaluate("(node) => getComputedStyle(node).backgroundImage.includes('data:image/webp')")
    if args.screenshots:
        page.screenshot(path=args.screenshots / "01-dashboard.png", full_page=True)
    print("PASS offline dashboard, sample label and embedded artwork")

    page.keyboard.press("PageDown")
    expect(page.get_by_role("heading", name="Game Library", exact=True)).to_be_visible()
    title = page.get_by_role("button", name="Aster Veil PPSA99101")
    title.focus()
    page.keyboard.press("ArrowRight")
    expect(page.get_by_role("heading", name="North Arc", exact=True).first).to_be_visible()
    title.focus()
    page.keyboard.press("Space")
    expect(title).to_have_attribute("aria-pressed", "true")
    page.get_by_role("button", name="Queue selected (1)").click()
    expect(page.get_by_text("Aster Veil", exact=True)).to_be_visible()
    page.get_by_role("button", name="Start sample transfer").click()
    expect(page.get_by_role("img", name="Sample transfer speed over time")).to_be_visible()
    page.wait_for_timeout(2900)
    expect(page.get_by_text("Copying", exact=True)).to_be_visible()
    if args.screenshots:
        page.screenshot(path=args.screenshots / "03-transfer.png", full_page=True)
    page.get_by_role("button", name="Cancel", exact=True).click()
    expect(page.get_by_text("Canceled", exact=False)).to_be_visible()
    print("PASS keyboard sections, directional focus, batch select and sample cancellation")

    page.get_by_role("navigation").get_by_role("button", name="Game Library").click()
    page.get_by_role("searchbox").fill("PPSA99102")
    expect(page.locator("#games button")).to_have_count(1)
    page.get_by_role("button", name="List view").click()
    expect(page.locator("#games .row")).to_have_count(1)
    page.get_by_role("button", name="Grid view").click()
    page.get_by_role("searchbox").clear()
    page.get_by_role("button", name="Ochre Signal PPSA99102").focus()
    if args.screenshots:
        page.screenshot(path=args.screenshots / "02-library.png", full_page=True)
    page.keyboard.press("Enter")
    expect(page.get_by_role("dialog")).to_be_visible()
    page.keyboard.press("Escape")
    expect(page.get_by_role("dialog")).not_to_be_visible()
    print("PASS search, view switching, local title detail and Escape")

    page.get_by_role("navigation").get_by_role("button", name="Installation History").click()
    expect(page.get_by_text("Sample file copy canceled", exact=False)).to_be_visible()
    page.get_by_role("navigation").get_by_role("button", name="Storage Analytics").click()
    expect(page.get_by_role("heading", name="Largest visible files")).to_be_visible()
    if args.screenshots:
        page.screenshot(path=args.screenshots / "04-analytics.png", full_page=True)
    print("PASS sample history and storage analytics")

    with TemporaryDirectory() as directory:
        root = Path(directory) / "Local USB"
        system = root / "Title" / "sce_sys"
        system.mkdir(parents=True)
        (system / "param.json").write_text(json.dumps({
            "titleId": "PPSA12345",
            "contentVersion": "01.002.000",
            "localizedParameters": {"defaultLanguage":"en-US", "en-US":{"titleName":"Local Test Game"}},
        }))
        icon = Path(__file__).resolve().parents[1] / "native" / "assets" / "fallback.png"
        (system / "icon0.png").write_bytes(icon.read_bytes())
        (root / "candidate.pkg").write_bytes(b"\x7fCNT")
        (root / "<test>.txt").write_text("read only")
        page.locator("#folder").set_input_files(str(root))
        expect(page.get_by_text("Local files", exact=True).first).to_be_visible()
        expect(page.get_by_role("button", name="Local Test Game PPSA12345")).to_be_visible()
        page.get_by_role("button", name="View title details").click()
        expect(page.get_by_role("dialog").get_by_text("Version 01.002.000", exact=False)).to_be_visible()
        expect(page.get_by_role("dialog").locator("img")).to_have_attribute("src", re.compile(r"blob:.*"))
        page.keyboard.press("Escape")
        page.get_by_role("navigation").get_by_role("button", name="File Manager").click()
        page.get_by_role("button", name="Local USB Folder").click()
        expect(page.get_by_text("<test>.txt", exact=True)).to_be_visible()
        page.get_by_role("button", name="Parent folder").click()
        expect(page.get_by_role("button", name="Local USB Folder")).to_be_visible()
        page.get_by_role("navigation").get_by_role("button", name="Storage Analytics").click()
        expect(page.get_by_text("Drive-level metrics aren’t exposed by the browser.")).to_be_visible()
        print("PASS browser folder import, real metadata, PNG blob, escaped filenames, and known capacity limitation")

    for width, height in [(390, 844), (1920, 1080), (3840, 2160)]:
        page.set_viewport_size({"width": width, "height": height})
        page.get_by_role("navigation").get_by_role("button", name="Dashboard", exact=True).click()
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    assert not errors, errors
    assert not remote, remote
    print("PASS three viewport widths, no uncaught page errors or network requests")
    browser.close()

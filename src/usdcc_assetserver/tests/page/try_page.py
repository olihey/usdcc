"""The server's page in a real browser (docs/done/ASSET_SERVER_WEB.md §6): logs in, uploads, publishes,
puts a label on, meets a file somebody else saved, removes, and manages a user.

Not a unittest, as it needs a store, a running server and Chrome. The workflow has all three:

    PAGE_TOKEN=… python tests/page/try_page.py --server http://127.0.0.1:8443 --library show

The token is of a user with `admin` in every library. The library's files named here are written.
"""

import argparse
import os
import re
from pathlib import Path
from tempfile import TemporaryDirectory

from playwright.sync_api import Page, expect, sync_playwright

HOSTILE = "<img src=x onerror=alert(1)>.txt"

# The page's own SHA-256 against the browser's, at every length around a block's end.
HASHES = """async () => {
    const { Sha256 } = await import("./js/sha256.js");
    const wrong = [];
    for (const length of [0, 1, 55, 56, 57, 63, 64, 65, 119, 120, 127, 128, 1000, 60001]) {
        const bytes = crypto.getRandomValues(new Uint8Array(length));
        const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
        const right = [...digest].map((byte) => byte.toString(16).padStart(2, "0")).join("");
        const pieces = new Sha256();
        for (let at = 0; at < length; at += 37) pieces.update(bytes.subarray(at, at + 37));
        if (pieces.hex() !== right || new Sha256().update(bytes).hex() !== right) wrong.push(length);
    }
    return wrong;
}"""


def log_in(page: Page, token: str) -> None:
    page.get_by_label("Token").fill(token)
    page.get_by_role("button", name="Log In").click()
    expect(page.get_by_role("button", name="Log Out")).to_be_visible()


def choose_files(page: Page, *files: Path) -> None:
    """Opens the upload dialog with `files`, as Upload… > Files… does."""
    page.get_by_role("button", name="Upload…").click()
    with page.expect_file_chooser() as chooser:
        page.get_by_role("menuitem", name="Files…").click()
    chooser.value.set_files(files)
    expect(page.get_by_role("dialog").get_by_role("button", name="Upload", exact=True)).to_be_enabled()


def send(page: Page) -> None:
    page.get_by_role("dialog").get_by_role("button", name="Upload", exact=True).click()


def row(page: Page, name: str):
    return page.locator(".list-pane tr.selectable").filter(has=page.get_by_title(name, exact=True))


def until_listed(page: Page, name: str) -> None:
    """Waits for the server's listing to have the file: the store reports it some seconds later."""
    for _ in range(60):
        page.get_by_role("button", name="Reload").click()
        page.wait_for_timeout(500)
        if row(page, name).count():
            return
    raise AssertionError(f"{name} isn't listed after 30 seconds")


def try_page(page: Page, server: str, library: str, token: str, folder: Path) -> None:
    page.goto(f"{server}/")
    expect(page).to_have_url(re.compile("/ui/$"))
    assert page.evaluate(HASHES) == []

    page.get_by_label("Token").fill("uas_wrong")
    page.get_by_role("button", name="Log In").click()
    expect(page.get_by_role("alert")).to_contain_text("isn't one this server knows")
    log_in(page, token)

    # Upload and publish: the store is at another address, so this is where CORS shows.
    page.goto(f"{server}/ui/#/{library}")
    crate, hostile = folder / "Crate.usda", folder / HOSTILE
    crate.write_text("#usda 1.0\n")
    hostile.write_text("text")
    choose_files(page, crate, hostile)
    page.get_by_label("Note").fill("First")
    send(page)
    expect(page.get_by_role("dialog")).to_have_count(0)
    expect(row(page, HOSTILE)).to_be_visible()

    # A label on the revision.
    row(page, "Crate.usda").click()
    revision = page.locator(".revision")
    expect(revision).to_have_count(1)
    expect(revision).to_contain_text("First")
    revision.get_by_role("button", name="Label").click()
    page.get_by_role("menuitem", name="approved").click()
    page.get_by_role("button", name="Put On").click()
    expect(row(page, "Crate.usda")).to_contain_text("approved → 1")

    # Two people with the file: the one who listed it first doesn't write over the other.
    other = page.context.browser.new_context().new_page()
    other.goto(f"{server}/ui/#/{library}")
    log_in(other, token)
    until_listed(other, "Crate.usda")
    crate.write_text("#usda 1.0\n# mine\n")
    choose_files(page, crate)
    theirs = folder / "theirs"
    theirs.mkdir()
    (theirs / "Crate.usda").write_text("#usda 1.0\n# theirs\n")
    choose_files(other, theirs / "Crate.usda")
    send(other)
    expect(other.get_by_role("dialog")).to_have_count(0)
    send(page)
    expect(page.get_by_role("dialog")).to_contain_text("Changed meanwhile")
    page.get_by_role("button", name="Replace 1 Anyway").click()
    expect(page.get_by_role("dialog")).to_have_count(0)
    expect(page.locator(".revision")).to_have_count(3)

    # Gone from the listing at once, and still gone when it's read again.
    row(page, HOSTILE).click()
    page.get_by_role("button", name="Remove…").click()
    page.get_by_role("dialog").get_by_role("button", name="Remove").click()
    expect(row(page, HOSTILE)).to_have_count(0)
    page.get_by_role("button", name="Reload").click()
    expect(row(page, "Crate.usda")).to_be_visible()
    expect(row(page, HOSTILE)).to_have_count(0)

    # A user made here logs in with the token shown, and may only read.
    page.goto(f"{server}/ui/#admin/users")
    page.get_by_role("button", name="Add User…").click()
    page.get_by_label("Name").fill("reader")
    page.get_by_label(f"{library}: read").check()
    page.get_by_role("button", name="Add", exact=True).click()
    made = page.get_by_role("dialog").get_by_label("Token", exact=True).input_value()
    page.get_by_role("button", name="Close").last.click()
    expect(page.locator(".admin")).to_contain_text("reader")
    other.get_by_role("button", name="Log Out").click()
    log_in(other, made)
    other.goto(f"{server}/ui/#/{library}")
    until_listed(other, "Crate.usda")
    expect(other.get_by_role("button", name="Upload…")).to_have_count(0)
    expect(other.get_by_role("link", name="Admin")).to_have_count(0)

    page.goto(f"{server}/ui/#admin/libraries")
    uploads = page.locator(".admin tbody tr").filter(has_text=library).locator("td").nth(4)
    expect(uploads).to_have_text("allowed")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--server", required=True, help="the server's address, as the store allows its page")
    parser.add_argument("--library", required=True)
    parser.add_argument("--shots", type=Path, help="a folder for pictures of the pages when something fails")
    args = parser.parse_args()
    with sync_playwright() as playwright, TemporaryDirectory() as folder:
        browser = playwright.chromium.launch(channel="chrome")
        page = browser.new_page()
        # An exception in the page's own scripts, or the alert of a file's name.
        wrong: list[str] = []
        page.on("pageerror", lambda error: wrong.append(str(error)))
        page.on("dialog", lambda shown: (wrong.append(f"{shown.type}: {shown.message}"), shown.dismiss()))
        try:
            try_page(page, args.server, args.library, os.environ["PAGE_TOKEN"], Path(folder))
        except BaseException:
            for at, one in enumerate([each for context in browser.contexts for each in context.pages]):
                if args.shots:
                    one.screenshot(path=args.shots / f"{at}.png")
            raise
        assert not wrong, wrong
        browser.close()
    print("The page: logged in, uploaded, published, labelled, replaced, removed, and made a user")


if __name__ == "__main__":
    main()

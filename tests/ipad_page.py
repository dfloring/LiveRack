# The iPad / web remote page in a real (headless) browser against a running
# LiveRack test build: live socket, meters, bypass, plugin view, edit mode.
# Uses LIVERACK_TEST_CHROME if set, otherwise Playwright's own Chromium.
import asyncio, os
from playwright.async_api import async_playwright
async def main():
    async with async_playwright() as p:
        chrome = os.environ.get("LIVERACK_TEST_CHROME")
        b = await p.chromium.launch(executable_path=chrome or None, args=["--no-sandbox"])
        pg = await b.new_page(viewport={"width": 1180, "height": 820})
        errors = []
        pg.on("pageerror", lambda e: errors.append(str(e)))
        # The server may still be starting when this runs: retry the page until it answers
        for _ in range(60):
            try:
                await pg.goto("http://localhost:8090/"); break
            except Exception:
                await pg.wait_for_timeout(500)
        # Wait for the live socket and the strips instead of a fixed time
        await pg.wait_for_function("live && live.readyState === 1 && document.querySelectorAll('.strip').length > 0", timeout=20000)
        st = lambda: pg.evaluate("fetch('/state').then(r=>r.json())")
        print("WEB live socket open:", await pg.evaluate("live && live.readyState === 1"), "strips:", await pg.locator(".strip").count())
        w1 = await pg.evaluate("document.querySelector('[data-m=\"4\"]').style.width")
        await pg.wait_for_timeout(700)
        w2 = await pg.evaluate("document.querySelector('[data-m=\"4\"]').style.width")
        print("WEB meter widths", w1, w2, "light ok:", await pg.evaluate("document.getElementById('light').className"))
        await pg.locator("[data-bypass='1']").click()
        await pg.wait_for_function("document.querySelector(\"[data-bypass='1']\").innerText.trim() === 'BYPASSED'", timeout=10000)
        s = await st(); print("WEB bypass via live:", s["racks"][1]["bypass"], "button:", await pg.locator("[data-bypass='1']").inner_text())
        await pg.locator("[data-bypass='1']").click()
        await pg.wait_for_function("document.querySelector(\"[data-bypass='1']\").innerText.trim() !== 'BYPASSED'", timeout=10000)
        # Tap a plugin. Right after the tap, hand the page a state with no view, as if the server
        # answered before it applied the select (#90): the page must keep the view, not close it.
        await pg.locator("[data-open='0:1']").click()
        await pg.evaluate("gotState(Object.assign({}, state, {view: undefined}), '0:1')")
        print("WEB tap survives an early state without a view:", await pg.evaluate("!!view && view.join(':') === '0:1'"))
        await pg.wait_for_function("state.view && state.view.name && document.getElementById('gui').className.includes('show')", timeout=8000)
        await pg.wait_for_timeout(1500)
        print("WEB sheet still open after the grace period:", await pg.evaluate("!!state.view && document.getElementById('gui').className.includes('show')"))
        print("WEB view over live:", await pg.evaluate("state.view && state.view.name"), "params", await pg.evaluate("state.view && state.view.params.length"),
              "plugin window shown:", await pg.evaluate("document.getElementById('gui').className"))
        # edit mode still lists shows/drivers over live
        await pg.goto("http://localhost:8090/"); await pg.wait_for_timeout(1200)
        await pg.click("#editBtn"); await pg.wait_for_timeout(800)
        print("WEB edit: add-plugin buttons", await pg.locator("[data-addp]").count(), "drivers in state", await pg.evaluate("state.drivers && state.drivers.length"))
        # Every visible button is at least fingertip size (#21)
        small = await pg.evaluate("[...document.querySelectorAll('button')].filter(b => b.offsetParent && (b.offsetHeight < 44)).map(b => b.id || b.className || b.textContent)")
        print("WEB buttons under 44px:", small, "(expect [])")
        # The page's greys and accent must match Source/Theme.h (they drifted once, #22)
        root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
        theme = open(os.path.join(root, "Source", "Theme.h")).read()
        import re
        def th(name): return "#" + re.search(r"Colour\s+" + name + r"\s*\{\s*0xff([0-9a-fA-F]{6})", theme).group(1).lower()
        want = {"--bg": th("background"), "--panel": th("panel"), "--raised": th("raised"), "--border": th("border"), "--accent": th("accent"), "--accent-deep": th("accentDeep"),
                "--strip": th("strip"), "--meter-back": th("meterBack"), "--ink-on-lit": th("inkOnLit"), "--text": th("text"), "--dim": th("textDim"),
                "--amber": th("amber"), "--green": th("green"), "--red": th("red")}
        got = {k: (await pg.evaluate("getComputedStyle(document.documentElement).getPropertyValue('%s')" % k)).strip().lower() for k in want}
        print("WEB theme matches Theme.h:", got == want, "" if got == want else (got, want))
        out = os.environ.get("LIVERACK_TEST_OUT")
        if out:
            await pg.screenshot(path=os.path.join(out, "ipad-page.png"))
        print("WEB errors:", errors)
        await b.close()
asyncio.run(main())

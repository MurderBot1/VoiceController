# A12 - browser-unix

**Mission:** the six browser tools (`browser_snapshot`, `browser_click`, `browser_type`, `browser_navigate`, `browser_get_text`, `browser_tabs`; reference: `src/tools/browser.cpp`, UI Automation on Windows) on macOS and Linux with identical names, schemas, tiers and safety rules.

**Owns:** `src/mac/browser_mac.mm` (Accessibility API / `AXUIElement`), `src/linux/browser_linux.cpp` (AT-SPI2 via `libatspi`/GDBus, X11 click injection via XTest), `src/posix/browser_common.cpp` (snapshot cache, element resolution by id/text, formatting - pure logic, shared), `cmake/modules/browser.cmake`, `tests/unix/test_browser_common.cpp`.
**Do not touch:** the Windows implementation, tool schemas.
**Depends on:** A11 conventions (`platform::run_process`, registration in `builtin_unix.cpp`).

## Deliverables
1. **Shared logic** (`browser_common`): element cache `[id] role "name"`, `resolve(id|text)`, auto-snapshot when the cache is empty and the call is by text, output formatting identical to the Windows tool, URL validation (http/https only; reject `javascript:`, `data:`, `file:`), password-field refusal, typing helper interface, "different browser window in front" guard. Unit-tested with a fake accessibility tree.
2. **macOS:** find the frontmost browser app (Safari, Chrome, Edge, Firefox, Brave, Arc, Opera, Vivaldi by bundle id), walk `AXWebArea` -> interactive roles (`AXLink`, `AXButton`, `AXTextField`, `AXCheckBox`, `AXRadioButton`, `AXPopUpButton`, `AXMenuItem`, `AXTab`), actions via `AXUIElementPerformAction(kAXPressAction)`, focus + CGEvent typing, `AXValue` for the URL bar, `AXTabGroup` for tabs; page text via `AXValue`/`AXStaticText` descendants. Chromium needs `AXEnhancedUserInterface`/`AXManualAccessibility` set on the app element to expose web content - set it, retry once after 700 ms. Needs the Accessibility permission (reuse A07's permission helper).
3. **Linux:** AT-SPI2 (browsers expose it when `QT_LINUX_ACCESSIBILITY_ALWAYS_ON`/`GNOME_ACCESSIBILITY=1`/Chrome `--force-renderer-accessibility` conditions are met; call `org.a11y.Status` to enable `IsEnabled`), roles `ROLE_LINK/PUSH_BUTTON/ENTRY/CHECK_BOX/...`, `Action` interface `DoAction`, `EditableText`, text via `Text` interface; fallback click via XTest at the element's extents when `DoAction` is absent. Wayland: AT-SPI still works for reading/actions; coordinates-based clicks are unavailable (say so in the error).
4. Registration: add to `builtin_unix.cpp` through a `register_browser_tools_unix(Registry&)` declared in `src/tools/builtin.h` (additive). Tier **moderate** for all, as on Windows.
5. Tests (headless CI): the shared logic, role mapping tables, URL validation, window-guard logic. Real browsers are manual QA.

## Acceptance / manual QA
Against a throwaway browser profile with a local test page (`examples/browser_test.html`, create it: link, button that changes `document.title`, text input, checkbox): snapshot lists the 4 elements, click/type/checkbox change the title, navigate to https://example.com works, `javascript:` rejected, password field refused. Record results for Safari, Chrome, Firefox (macOS) and Chrome/Firefox (GNOME X11 + Wayland).

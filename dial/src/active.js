// Only the app ID crosses the session bus. No window captions or window history.
function activated(window) {
    const id = window ? String(window.desktopFileName || window.resourceClass || "") : "";
    if (/^px13-dial-menu(\.desktop)?$/i.test(id)) return;
    callDBus("org.px13.DialPad", "/DialPad", "org.px13.DialPad", "AppChanged", id);
}
workspace.windowActivated.connect(activated);
activated(workspace.activeWindow);

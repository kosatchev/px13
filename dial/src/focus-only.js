// The common profile only needs a boundary between gestures.
function activated() {
    callDBus("org.px13.DialPad", "/DialPad", "org.px13.DialPad", "AppChanged", "");
}
workspace.windowActivated.connect(activated);
activated();

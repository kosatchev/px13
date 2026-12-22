"""ASUS DialPad Driver 2.7.0 • PX13 PixArt 093A:3034."""
from libevdev import EV_KEY

top_right_icon_width = top_right_icon_height = 246
circle_center_x, circle_center_y = 524, 492
circle_diameter = 905
center_button_diameter = 358

app_shortcuts = {
    "none": {
        "center": [{"key": EV_KEY.KEY_MUTE, "trigger": "release", "duration": 0.02}],
        "clockwise": [{"key": EV_KEY.KEY_VOLUMEUP, "trigger": "immediate", "title": "Volume"}],
        "counterclockwise": [{"key": EV_KEY.KEY_VOLUMEDOWN, "trigger": "immediate", "title": "Volume"}],
    }
}

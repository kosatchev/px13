#pragma once
#include <QtCore/qnamespace.h>
#include <linux/input-event-codes.h>
#include <array>

// One Qt chord, interpreted as physical keys in the standard US layout.
// Do not use platform scan codes from the recording widget or a profile.
namespace Shortcut {
struct Chord {
    std::array<int,5> codes{};
    int size=0;
};
inline int keyCode(int key) {
    constexpr int letters[]={KEY_A,KEY_B,KEY_C,KEY_D,KEY_E,KEY_F,KEY_G,KEY_H,KEY_I,KEY_J,
        KEY_K,KEY_L,KEY_M,KEY_N,KEY_O,KEY_P,KEY_Q,KEY_R,KEY_S,KEY_T,KEY_U,KEY_V,KEY_W,KEY_X,KEY_Y,KEY_Z};
    if (key>=Qt::Key_A && key<=Qt::Key_Z) return letters[key-Qt::Key_A];
    if (key>=Qt::Key_1 && key<=Qt::Key_9) return KEY_1+key-Qt::Key_1;
    if (key>=Qt::Key_F1 && key<=Qt::Key_F10) return KEY_F1+key-Qt::Key_F1;
    if (key>=Qt::Key_F13 && key<=Qt::Key_F24) return KEY_F13+key-Qt::Key_F13;
    switch (key) {
    case Qt::Key_F11:return KEY_F11;
    case Qt::Key_F12:return KEY_F12;
    case Qt::Key_0:return KEY_0;
    case Qt::Key_Left:return KEY_LEFT;
    case Qt::Key_Right:return KEY_RIGHT;
    case Qt::Key_Up:return KEY_UP;
    case Qt::Key_Down:return KEY_DOWN;
    case Qt::Key_Home:return KEY_HOME;
    case Qt::Key_End:return KEY_END;
    case Qt::Key_PageUp:return KEY_PAGEUP;
    case Qt::Key_PageDown:return KEY_PAGEDOWN;
    case Qt::Key_Space:return KEY_SPACE;
    case Qt::Key_Tab:return KEY_TAB;
    case Qt::Key_Return:return KEY_ENTER;
    case Qt::Key_Escape:return KEY_ESC;
    case Qt::Key_Backspace:return KEY_BACKSPACE;
    case Qt::Key_Delete:return KEY_DELETE;
    case Qt::Key_Insert:return KEY_INSERT;
    case Qt::Key_Minus:return KEY_MINUS;
    case Qt::Key_Equal:case Qt::Key_Plus:return KEY_EQUAL;
    case Qt::Key_Comma:return KEY_COMMA;
    case Qt::Key_Period:return KEY_DOT;
    case Qt::Key_Slash:return KEY_SLASH;
    case Qt::Key_BracketLeft:return KEY_LEFTBRACE;
    case Qt::Key_BracketRight:return KEY_RIGHTBRACE;
    default:return 0;
    }
}
inline Chord parse(int value) {
    auto combo=QKeyCombination::fromCombined(value);
    const int key=combo.key();
    auto mods=combo.keyboardModifiers();
    const int code=keyCode(key);
    if (!code || (mods & ~(Qt::ControlModifier|Qt::AltModifier|Qt::ShiftModifier|Qt::MetaModifier))) return {};
    if (key<Qt::Key_Escape && !(mods & (Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier))) return {};
    Chord chord;
    if (mods.testFlag(Qt::ControlModifier)) chord.codes[chord.size++]=KEY_LEFTCTRL;
    if (mods.testFlag(Qt::AltModifier)) chord.codes[chord.size++]=KEY_LEFTALT;
    if (mods.testFlag(Qt::ShiftModifier) || key==Qt::Key_Plus) chord.codes[chord.size++]=KEY_LEFTSHIFT;
    if (mods.testFlag(Qt::MetaModifier)) chord.codes[chord.size++]=KEY_LEFTMETA;
    chord.codes[chord.size++]=code;
    return chord;
}
}

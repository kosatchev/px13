// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QLineEdit>
#include <QSpinBox>

namespace px13 {
// With keyboard tracking disabled the text may already be a new user
// choice while value() still returns the previous number.
class Q_DECL_HIDDEN PercentEditor : public QSpinBox {
public:
    explicit PercentEditor(int minimum) {
        setRange(minimum,100);
        setSuffix("%");
        setKeyboardTracking(false);
    }
    bool editing() const { return cleanText()!=textFromValue(value()); }
    template<class Changed> void onEdit(QObject *context,Changed changed) {
        connect(lineEdit(),&QLineEdit::textEdited,context,changed);
        connect(this,&QSpinBox::editingFinished,context,changed);
    }
    bool commitText() {
        if (!editing()) return true;
        if (!hasAcceptableInput()) return false;
        interpretText();
        return true;
    }
};
}

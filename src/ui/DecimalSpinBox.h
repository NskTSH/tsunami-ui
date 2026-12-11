#pragma once

#include <QDoubleSpinBox>
#include <QLocale>

// A spin box that keeps its precision but shows a value without trailing
// zeros: "0.01" rather than "0.010000000000", "7" rather than "7.00".
class DecimalSpinBox : public QDoubleSpinBox
{
public:
    using QDoubleSpinBox::QDoubleSpinBox;

    QString textFromValue(double value) const override
    {
        const QLocale numbers = locale();
        QString text = numbers.toString(value, 'f', decimals());
        if (!isGroupSeparatorShown()) text.remove(numbers.groupSeparator());
        const QString point = numbers.decimalPoint();
        if (!point.isEmpty() && text.contains(point)) {
            const QString zero = numbers.zeroDigit();
            while (text.endsWith(zero)) text.chop(zero.size());
            if (text.endsWith(point)) text.chop(point.size());
        }
        return text;
    }
};

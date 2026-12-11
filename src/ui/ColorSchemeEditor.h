#pragma once

#include "ColorScheme.h"

#include <QDialog>
#include <QWidget>

#include <functional>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

class ColorSchemeCatalog;
class ColorScaleWidget;
class ColorSwatchButton;
class QAction;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QRadioButton;
class QSlider;
class QTabWidget;
class QTableWidget;
class QToolButton;
class QVBoxLayout;

using ValueRange = std::pair<double, double>;

// The colouring chosen in the palette window.
struct ColorSchemeChoice
{
    // What the layer stores (PaletteReference): a standard name or an inline scheme.
    QString reference;
    ColorScheme scheme;
    // The catalogue scheme picked; empty when the layer has its own.
    QString sharedName;
    // Ends of the scale in the unit; nullopt - those of the data (automatic).
    std::optional<ValueRange> limits;
};

// What the palette window edits: a layer's colouring, and where the choice goes.
struct ColorSchemeEditContext
{
    QString propertyName;
    QString unit;
    // Decimals the values are written with; nullopt - as many as a value needs.
    std::optional<int> decimals;
    double dataLow = std::numeric_limits<double>::quiet_NaN();
    double dataHigh = std::numeric_limits<double>::quiet_NaN();
    bool canDefineLimits = true;
    bool canUseLogarithmicScale = true;
    bool anchorLevelsByDefault = true;
    bool canPublishShared = true;
    std::optional<ValueRange> definedLimits;
    // The layer's palette now.
    QString paletteReference;
    // nullptr - the application catalogue.
    ColorSchemeCatalog* catalog = nullptr;
    // Gives the choice to the layer (Apply, OK, or every step with auto-apply).
    std::function<void(const ColorSchemeChoice&)> apply;
};

// The colour scheme of a layer as a control, laid out as the PetroGM colour
// scheme window (itself modelled on Petrel's Colors tab): a shared scheme or the
// layer's own, the ends of the scale, the scale with its levels («Scale»:
// markers on a ruler; «Table»: levels as rows of value and colour), the
// colouring of the selected interval on the left and the tools on the right.
class ColorSchemeEditor : public QWidget
{
    Q_OBJECT

public:
    explicit ColorSchemeEditor(ColorSchemeEditContext context, QWidget* parent = nullptr);
    ~ColorSchemeEditor() override;

    ColorSchemeChoice choice() const;
    void applyNow();
    // Commits a table cell being edited; false when its text is not a number.
    bool finishEdit();

    // State and operations, also driven by the tests.
    const ColorScheme& editedScheme() const { return scheme_; }
    bool isOwn() const { return own_; }
    bool limitsDefined() const { return limitsDefined_; }
    ValueRange range() const;
    ColorScaleWidget* scaleView() const { return scale_; }
    QTableWidget* table() const { return table_; }
    bool canUndo() const { return historyIndex_ > 0; }
    bool canRedo() const { return historyIndex_ + 1 < static_cast<int>(history_.size()); }
    void undo();
    void redo();
    void resetToInitial();
    void selectSharedScheme(const QString& name);
    void makeOwn();
    void makeShared();
    void reverseScheme();
    void makeDiscreteWithStep(double step);
    void setLimitsDefined(bool defined);
    void setLimits(double low, double high);
    void setLogarithmic(bool logarithmic);
    void setUndefinedColor(std::optional<QRgb> color);
    void setLevelValue(int index, double value);
    void setLevelColor(int index, QRgb color, int side = 0);
    void selectLevel(int index);
    bool saveAsShared(const QString& name, bool confirmReplace = true);

signals:
    void applied(const ColorSchemeChoice& choice);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct State
    {
        ColorScheme scheme;
        bool own = false;
        QString sharedName;
        bool limitsDefined = false;
        ValueRange limits;
    };
    enum class TableInsert { Widest, Above, Below };

    void createTopBlock(QVBoxLayout* layout);
    void createLimitsBlock(QVBoxLayout* layout);
    QWidget* createIntervalColumn();
    QWidget* createTabs();
    QWidget* createToolbar();
    void createLevelMenu();

    void loadInitialState();
    void resetHistory();
    State snapshot() const;
    void restore(const State& state);
    void commit();
    void afterHistoryMove();

    void editScheme(const std::function<void(ColorScheme&)>& change);
    void editInterval(const std::function<void(ColorSchemeInterval&)>& change);
    void setSolid(bool solid);
    void setInterpolation(ColorInterpolation interpolation);
    void sliderMoved(const std::function<void(ColorSchemeInterval&)>& change);
    void commitSlider();
    void saveAsSharedFromUi();
    ValueRange defaultLimits() const;
    void takeLimitsFromData();
    void remapLevels(ValueRange before, ValueRange after);
    void endEditDone();
    bool typedValue(QLineEdit* edit, double limit, double* value, bool* typed) const;
    void makeDiscreteFromUi();
    void deleteSelectedLevel();
    void addLevel(TableInsert where);
    int widestInterval() const;
    void selectLevelOfRow();
    void tableItemChanged(int row, int column);

    void refreshAfterLiveChange();
    void refreshSelection();
    void refreshAll();
    void refreshTable();
    void refreshIntervalControls();
    void refreshToolbar();
    void placeEndEdits();
    void fillSchemeCombo();
    QString statusText() const;
    QString caption() const;

    bool rangeValid() const;
    bool logScale() const;
    QString format(double value) const;
    static bool parse(const QString& text, double* value);
    static double niceStep(double raw);

    ColorSchemeEditContext context_;
    ColorSchemeCatalog* catalog_ = nullptr;
    ColorScheme scheme_;
    bool own_ = false;
    QString sharedName_;
    bool limitsDefined_ = false;
    ValueRange limits_;
    std::vector<State> history_;
    int historyIndex_ = -1;
    std::optional<State> resetState_;
    bool loading_ = false;
    bool sliderPending_ = false;

    QLabel* statusLabel_ = nullptr;
    QRadioButton* sharedRadio_ = nullptr;
    QRadioButton* ownRadio_ = nullptr;
    QComboBox* schemeCombo_ = nullptr;
    QLabel* nameLabel_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
    QPushButton* saveSharedButton_ = nullptr;
    QRadioButton* limitsDefinedRadio_ = nullptr;
    QRadioButton* limitsAutoRadio_ = nullptr;
    QPushButton* fromDataButton_ = nullptr;
    QCheckBox* solidCheck_ = nullptr;
    QRadioButton* hsvMaxRadio_ = nullptr;
    QRadioButton* hsvMinRadio_ = nullptr;
    QRadioButton* rgbRadio_ = nullptr;
    QCheckBox* emphasizeCheck_ = nullptr;
    QCheckBox* nonLinearCheck_ = nullptr;
    QSlider* saturationSlider_ = nullptr;
    QSlider* valueSlider_ = nullptr;
    QLabel* undefinedLabel_ = nullptr;
    ColorSwatchButton* undefinedButton_ = nullptr;
    QToolButton* undefinedClearButton_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    ColorScaleWidget* scale_ = nullptr;
    QLineEdit* maxEdit_ = nullptr;
    QLineEdit* minEdit_ = nullptr;
    QLabel* maxLabel_ = nullptr;
    QLabel* minLabel_ = nullptr;
    QTableWidget* table_ = nullptr;
    QToolButton* addRowButton_ = nullptr;
    QToolButton* addAboveButton_ = nullptr;
    QToolButton* addBelowButton_ = nullptr;
    QToolButton* removeRowButton_ = nullptr;
    QToolButton* autoApplyButton_ = nullptr;
    QToolButton* discreteButton_ = nullptr;
    QToolButton* logButton_ = nullptr;
    QToolButton* reverseButton_ = nullptr;
    QToolButton* anchorsButton_ = nullptr;
    QToolButton* zeroButton_ = nullptr;
    QToolButton* deleteLevelButton_ = nullptr;
    QToolButton* twoColorButton_ = nullptr;
    QToolButton* resetButton_ = nullptr;
    QToolButton* undoButton_ = nullptr;
    QToolButton* redoButton_ = nullptr;
    QMenu* levelMenu_ = nullptr;
    QAction* deleteLevelAction_ = nullptr;
    QAction* twoColorAction_ = nullptr;
};

// The palette window: the editor with the footer of the application's dialogs.
class ColorSchemeDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ColorSchemeDialog(ColorSchemeEditContext context, QWidget* parent = nullptr);
    ColorSchemeEditor* editor() const { return editor_; }

private:
    ColorSchemeEditor* editor_ = nullptr;
};

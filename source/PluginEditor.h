#pragma once
#include "PluginProcessor.h"
#include "CompactRadioStyle.h"
#include "ComponentThemeEditor.h"
#include <cmath>
#include <functional>

class AfterglowAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                            public juce::DragAndDropContainer,
                                            private juce::Timer,
                                            private juce::ListBoxModel
{
public:
    explicit AfterglowAudioProcessorEditor(AfterglowAudioProcessor&);
    ~AfterglowAudioProcessorEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseEnter(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
private:
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    class DetentedSlider final : public juce::Slider
    {
    public:
        std::function<bool()> onSavedStateReset;
        std::function<bool()> onDefaultStateReset;

        void setCentreDetent(double value, double radius)
        {
            centreDetent = value;
            detentRadius = juce::jmax(0.0, radius);
            centreDetentEnabled = true;
            getProperties().set("hasCentreDetent", true);
            getProperties().set("centreDetentValue", value);
        }

        void clearCentreDetent()
        {
            centreDetentEnabled = false;
            getProperties().remove("hasCentreDetent");
            getProperties().remove("centreDetentValue");
        }

        double snapValue(double attemptedValue, DragMode dragMode) override
        {
            if (centreDetentEnabled && dragMode != notDragging
                && std::abs(attemptedValue - centreDetent) <= detentRadius)
                return centreDetent;

            return attemptedValue;
        }

        void mouseDown(const juce::MouseEvent& event) override
        {
            if (event.mods.isMiddleButtonDown())
            {
                if (onDefaultStateReset != nullptr)
                    onDefaultStateReset();
                return;
            }

            juce::Slider::mouseDown(event);
            fineDragging = event.mods.isLeftButtonDown() && event.mods.isShiftDown();
            fineLastPosition = event.position;
            fineContinuousProportion = valueToProportionOfLength(getValue());
        }

        void mouseDrag(const juce::MouseEvent& event) override
        {
            // Shift can be pressed after a normal drag has already begun.
            // Take over from the actual current value, never the original
            // mouse-down position, so changing precision does not jump.
            if (! fineDragging && event.mods.isLeftButtonDown()
                && event.mods.isShiftDown())
            {
                fineDragging = true;
                fineLastPosition = event.position;
                fineContinuousProportion = valueToProportionOfLength(getValue());
                return;
            }
            if (! fineDragging)
            {
                juce::Slider::mouseDrag(event);
                return;
            }
            const double travel = getSliderStyle() == juce::Slider::LinearHorizontal
                ? static_cast<double>(event.position.x - fineLastPosition.x)
                : static_cast<double>(fineLastPosition.y - event.position.y);
            fineLastPosition = event.position;
            fineContinuousProportion = juce::jlimit(0.0, 1.0,
                fineContinuousProportion
                    + travel / (event.mods.isShiftDown() ? 320.0 : 80.0));
            setValue(proportionOfLengthToValue(fineContinuousProportion),
                     juce::sendNotificationSync);
        }

        void mouseUp(const juce::MouseEvent& event) override
        {
            fineDragging = false;
            juce::Slider::mouseUp(event);
        }

        void mouseWheelMove(const juce::MouseEvent& event,
                            const juce::MouseWheelDetails& wheel) override
        {
            if (! event.mods.isShiftDown() || wheel.deltaY == 0.0f
                || ! isEnabled())
            {
                juce::Slider::mouseWheelMove(event, wheel);
                return;
            }
            const double direction = wheel.deltaY > 0.0f ? 1.0 : -1.0;
            const double proportion = juce::jlimit(0.0, 1.0,
                valueToProportionOfLength(getValue()) + direction * 0.005);
            double nextValue = proportionOfLengthToValue(proportion);
            if (getInterval() > 0.0
                && std::abs(nextValue - getValue()) < getInterval() * 0.5)
                nextValue = getValue() + direction * getInterval();
            setValue(nextValue, juce::sendNotificationSync);
        }

        void mouseDoubleClick(const juce::MouseEvent& event) override
        {
            if (! event.mods.isLeftButtonDown())
                return;

            if (onSavedStateReset != nullptr && onSavedStateReset())
                return;

            juce::Slider::mouseDoubleClick(event);
        }

    private:
        bool fineDragging = false;
        juce::Point<float> fineLastPosition;
        double fineContinuousProportion = 0.0;
        double centreDetent = 0.0;
        double detentRadius = 0.0;
        bool centreDetentEnabled = false;
    };

    class SteppedComboBox final : public juce::ComboBox
    {
    public:
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
        {
            if (! isEnabled() || getNumItems() <= 0 || std::abs(wheel.deltaY) < 0.0001f)
                return;

            const int direction = wheel.deltaY > 0.0f ? -1 : 1;
            const auto now = juce::Time::getMillisecondCounter();
            if (direction == lastWheelDirection && now - lastWheelTimeMs < 100u)
                return;

            lastWheelDirection = direction;
            lastWheelTimeMs = now;
            const int selected = getSelectedItemIndex();
            const int current = selected >= 0 ? selected
                : (direction > 0 ? -1 : getNumItems());
            const int next = juce::jlimit(
                0, getNumItems() - 1, current + direction);
            if (next != selected)
                setSelectedItemIndex(next, juce::sendNotificationSync);
        }

    private:
        juce::uint32 lastWheelTimeMs = 0;
        int lastWheelDirection = 0;
    };

    class PresetDisplayLabel final : public juce::Label
    {
    public:
        std::function<void(int)> onStep;
        std::function<void()> onShowMenu;

        void paint(juce::Graphics&) override;
        void mouseDown(const juce::MouseEvent&) override;
        void mouseWheelMove(const juce::MouseEvent&,
                            const juce::MouseWheelDetails&) override;

    private:
        juce::uint32 lastWheelTimeMs = 0;
        int lastWheelDirection = 0;
    };

    class PresetListBox final : public juce::ListBox
    {
    public:
        using juce::ListBox::ListBox;
        std::function<bool(int)> onHorizontalStep;

        bool keyPressed(const juce::KeyPress& key) override
        {
            int direction = 0;
            if (key.getKeyCode() == juce::KeyPress::leftKey)
                direction = -1;
            else if (key.getKeyCode() == juce::KeyPress::rightKey)
                direction = 1;

            if (direction != 0 && onHorizontalStep != nullptr
                && onHorizontalStep(direction))
                return true;

            return juce::ListBox::keyPressed(key);
        }
    };

    class ParameterDragLabel final : public juce::Label
    {
    public:
        std::function<juce::String()> parameterIdProvider;
        bool dragHandleOnly = false;
        bool dragHandleRight = false;
        void setTargetAppearance(bool assigned, juce::Colour accent);
        void refreshThemeColour();
        void paint(juce::Graphics&) override;
        void mouseDrag(const juce::MouseEvent&) override;

    private:
        bool targetAssigned = false;
        juce::Colour targetAccent { 0xff34d6c6 };
    };

    struct Dial
    {
        DetentedSlider slider;
        ParameterDragLabel label;
        std::unique_ptr<SliderAttachment> attachment;
        juce::String help;
        juce::String parameterId;
    };
    class SequencerPanel;
    class MidiLearnOverlay;
    class LookAndFeel final : public juce::LookAndFeel_V4,
                              public afterglowTheme::PaletteProvider
    {
    public:
        explicit LookAndFeel(bool compactPopupFont = false,
                             bool zoomPopup = false);
        void setThemePalette(const afterglowTheme::Palette& palette);
        const afterglowTheme::Palette& getThemePalette() const noexcept override
        {
            return *componentPalette;
        }
        juce::Label* createSliderTextBox(juce::Slider&) override;
        juce::Font getPopupMenuFont() override;
        juce::Font getComboBoxFont(juce::ComboBox&) override;
        void drawRotarySlider(juce::Graphics&, int, int, int, int,
                              float, float, float, juce::Slider&) override;
        void drawLinearSlider(juce::Graphics&, int, int, int, int,
                              float, float, float,
                              juce::Slider::SliderStyle,
                              juce::Slider&) override;
        void drawToggleButton(juce::Graphics&, juce::ToggleButton&,
                              bool, bool) override;
        void drawPopupMenuItem(juce::Graphics&, const juce::Rectangle<int>&,
                               bool, bool, bool, bool, bool,
                               const juce::String&, const juce::String&,
                               const juce::Drawable*, const juce::Colour*) override;
        void drawPopupMenuSectionHeader(
            juce::Graphics&, const juce::Rectangle<int>&,
            const juce::String&) override;
        void getIdealPopupMenuSectionHeaderSizeWithOptions(
            const juce::String&, int, int&, int&,
            const juce::PopupMenu::Options&) override;
        void drawPopupMenuBackground(juce::Graphics&, int, int) override;
        juce::PopupMenu::Options getOptionsForComboBoxPopupMenu(
            juce::ComboBox&, juce::Label&) override;
        void setPopupBorderColour(juce::Colour colour)
        {
            popupBorderColour = colour;
        }
        juce::Colour getPopupBorderColour() const noexcept
        {
            return popupBorderColour;
        }
    private:
        afterglowTheme::Palette initialPalette
            = afterglowTheme::factoryPalette();
        const afterglowTheme::Palette* componentPalette = &initialPalette;
        juce::Colour popupBorderColour { 0xff1479b8 };
        bool useCompactPopupFont = false;
        bool useZoomPopup = false;
    };
    class FolderTreeItem;
    AfterglowAudioProcessor& processor;
    LookAndFeel lookAndFeel;
    LookAndFeel zoomLookAndFeel { false, true };
    juce::Component content;
    juce::ToggleButton componentThemeButton;
    std::unique_ptr<afterglowTheme::ComponentThemeEditor>
        componentThemeEditor;
    std::vector<std::unique_ptr<Dial>> dials;
    std::vector<Dial*> modeDials;
    juce::ToggleButton twinTapeCharacterPageButton;
    Dial* leftTimeDial = nullptr;
    Dial* rightTimeDial = nullptr;
    Dial* feedbackDial = nullptr;
    Dial* modulationAmountDial = nullptr;
    static constexpr size_t multiTapCount = 4;
    std::array<Dial*, multiTapCount> tapTimeDials {};
    std::array<Dial*, multiTapCount> tapPanDials {};
    std::array<Dial*, multiTapCount> tapLevelDials {};
    Dial* pitchShiftDial = nullptr;
    Dial* pitchDetuneDial = nullptr;
    Dial* lowCutDial = nullptr;
    Dial* highCutDial = nullptr;
    Dial* mixDial = nullptr;
    Dial* themeDial = nullptr;
    Dial* browserMixDial = nullptr;
    juce::Image logoImage;
    juce::ToggleButton logoMenuButton;
    juce::Label versionLabel;
    SteppedComboBox modeBox;
    juce::Label modeLabel;
    std::unique_ptr<juce::ParameterAttachment> modeAttachment;
    SteppedComboBox distortionTypeBox;
    juce::Label distortionTypeLabel;
    std::unique_ptr<juce::ParameterAttachment> distortionTypeAttachment;
    juce::ToggleButton freezeButton;
    std::unique_ptr<juce::ParameterAttachment> freezeAttachment;
    juce::ToggleButton freezeModeButton;
    std::unique_ptr<juce::ParameterAttachment> freezeModeAttachment;
    Dial* freezeBufferDial = nullptr;
    Dial* freezeTimeDial = nullptr;
    dca::compactRadio::LedLabelToggle freezeSyncButton;
    std::unique_ptr<juce::ParameterAttachment> freezeSyncAttachment;
    dca::compactRadio::LedLabelToggle linkButton { "Link L/R" };
    std::unique_ptr<juce::ParameterAttachment> linkAttachment;
    juce::ToggleButton syncLeftButton;
    juce::ToggleButton syncRightButton;
    std::unique_ptr<juce::ParameterAttachment> syncLeftAttachment;
    std::unique_ptr<juce::ParameterAttachment> syncRightAttachment;
    dca::compactRadio::LedLabelToggle pingPongButton { "Ping-Pong" };
    std::unique_ptr<juce::ParameterAttachment> pingPongAttachment;
    std::unique_ptr<juce::ParameterAttachment> delayStyleAttachment;
    juce::ToggleButton multiTapButton;
    std::unique_ptr<juce::ParameterAttachment> multiTapAttachment;
    juce::ToggleButton multiTapSyncButton;
    std::unique_ptr<juce::ParameterAttachment> multiTapSyncAttachment;
    std::array<juce::ToggleButton, multiTapCount> tapEnableButtons;
    std::array<std::unique_ptr<juce::ParameterAttachment>, multiTapCount>
        tapEnableAttachments;
    juce::ToggleButton bypassButton;
    std::unique_ptr<juce::ParameterAttachment> bypassAttachment;
    juce::ToggleButton mixLockButton;
    juce::ToggleButton presetBrowserButton;
    juce::ToggleButton previousPresetButton;
    juce::ToggleButton nextPresetButton;
    PresetDisplayLabel currentPresetLabel;
    juce::TreeView presetFolderTree;
    PresetListBox presetList { "Preset list", this };
    juce::Label presetFolderLabel;
    juce::Label presetListLabel;
    juce::ToggleButton presetSaveButton;
    juce::ToggleButton presetSaveAsButton;
    juce::ToggleButton presetOpenFolderButton;
    DetentedSlider echoOffsetSlider;
    juce::Label echoOffsetLabel;
    std::unique_ptr<SliderAttachment> echoOffsetAttachment;
    juce::ToggleButton randomButton { "!!!" };
    juce::ToggleButton midiLearnButton;
    juce::ToggleButton sequencerButton { "SEQ" };
    juce::ToggleButton sequencerPowerButton;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>
        sequencerPowerAttachment;
    std::unique_ptr<SequencerPanel> sequencerPanel;
    std::unique_ptr<MidiLearnOverlay> midiLearnOverlay;
    std::unique_ptr<FolderTreeItem> presetFolderRoot;
    std::unique_ptr<juce::FileChooser> presetFileChooser;
    std::unique_ptr<juce::AlertWindow> presetFolderNameWindow;
    std::unique_ptr<juce::AlertWindow> presetOverwriteWindow;
    juce::Array<juce::File> visiblePresetFiles;
    juce::File selectedPresetFolder;
    juce::File currentPresetFile;
    juce::File copiedPresetFile;
    juce::StringArray favouritePresetPaths;
    juce::Label information;
    static constexpr int designWidth = 926;
    static constexpr int collapsedDesignHeight = 276;
    static constexpr int expandedDesignHeight = 530;
    int activeDesignHeight() const noexcept
    {
        return sequencerOpen ? expandedDesignHeight : collapsedDesignHeight;
    }
    Dial* addDial(const char*, const char*, const char*, bool attachToParameter = true);
    bool restoreDialFromSavedState(Dial&);
    void showLogoZoomMenu();
    void setZoomPercent(int);
    void synchroniseLinkedTimeControls();
    void synchroniseDelayStyleFromTimingControls();
    void updateTimeControlState();
    void updateModeControlState();
    void updateContextSensitiveHelp(int selectedMode);
    juce::Colour themeAccent() const;
    juce::Colour colourBarColour() const;
    void refreshComponentTheme();
    void paintPanelSurround(juce::Graphics&, juce::Rectangle<float>,
                            float globalY) const;
    void setPresetBrowserOpen(bool);
    void updatePresetBrowserVisibility();
    void rebuildPresetFolderTree();
    void selectPresetFolder(const juce::File&);
    void selectFavouritePresets();
    void refreshPresetList();
    void updatePresetNavigationDisplay();
    void updateEditorResizeLimits();
    void setSequencerOpen(bool);
    void setMidiLearnMode(bool);
    void updateSequencerTargetHighlights();
    void updateAnimatedParameterDisplays();
    void randomiseDelayParameters();
    bool handlePresetCursorKey(int direction);
    void stepPreset(int direction);
    void showPresetQuickMenu();
    void loadPresetFile(const juce::File&);
    void loadPresetAtBrowserCell(int row, int column);
    void showPresetContextMenu(const juce::File&, juce::Point<int>);
    void showPresetFolderContextMenu(const juce::File&, bool,
                                     juce::Point<int>);
    void copyPreset(const juce::File&);
    void pastePresetIntoFolder(const juce::File&);
    void showCreatePresetFolderDialog(const juce::File&);
    void confirmDeletePreset(const juce::File&);
    void confirmDeletePresetFolder(const juce::File&);
    juce::Array<juce::File> favouritePresetFiles() const;
    juce::Array<juce::File> navigationPresetFiles() const;
    bool isPresetFavourite(const juce::File&) const;
    void togglePresetFavourite(const juce::File&);
    void loadFavouritePresets();
    void saveFavouritePresets() const;
    void saveCurrentPreset();
    void requestPresetSave(const juce::File&, bool saveAs);
    void writePresetFile(const juce::File&, bool saveAs,
                         bool overwriteConfirmed);
    void showPresetSaveAs();
    int getNumRows() override;
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override;
    void listBoxItemClicked(int, const juce::MouseEvent&) override;
    void returnKeyPressed(int) override;
    void selectedRowsChanged(int) override;
    void setFreezeActiveFromUi(bool active);
    void timerCallback() override;
    void saveInterfaceSettings(bool setZoomDefault = false) const;
    bool closingEditor = false;
    int observedEditorWidth = designWidth;
    double observedThemeValue = 100.0;
    int stableSettingsTicks = 0;
    bool settingsDirty = false;
    bool updatingFreezeControls = false;
    bool restoringLockedMix = false;
    double lockedMixValue = 35.0;
    bool presetBrowserOpen = false;
    bool favouritesViewSelected = false;
    bool sequencerOpen = false;
    bool midiLearnMode = false;
    bool zoomMenuOpen = false;
    bool zoomTrackingReady = false;
    bool previousPresetKeyDown = false;
    bool nextPresetKeyDown = false;
    int selectedPresetBrowserColumn = 0;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AfterglowAudioProcessorEditor)
};

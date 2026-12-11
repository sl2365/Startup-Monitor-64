#pragma once
#include "ThemePalette.h"
#include <optional>
#include <functional>
#include <memory>
#include <cmath>
#include <string_view>

namespace afterglowTheme
{
using Rect=juce::Rectangle<int>;
// Opaque RGB only: accept #RRGGBB or RRGGBB, without interpreting partial input.
inline std::optional<std::uint32_t> parseThemeHex(std::string_view code) noexcept
{
    if (!code.empty() && code.front()=='#') code.remove_prefix(1);
    if (code.size()!=6) return std::nullopt;
    std::uint32_t rgb=0;
    for (const char c:code)
    {
        unsigned digit=0;
        if (c>='0' && c<='9') digit=static_cast<unsigned>(c-'0');
        else if (c>='a' && c<='f') digit=static_cast<unsigned>(c-'a'+10);
        else if (c>='A' && c<='F') digit=static_cast<unsigned>(c-'A'+10);
        else return std::nullopt;
        rgb=(rgb<<4u)|digit;
    }
    return rgb|0xff000000u;
}
inline void textAt(juce::Graphics& g, const juce::String& text, Rect b, juce::Colour c,
                   float size=11.f, bool bold=false, juce::Justification align=juce::Justification::centred)
{
    g.setColour(c);
    g.setFont(juce::Font(juce::FontOptions(size,bold?juce::Font::bold:juce::Font::plain)));
    g.drawFittedText(text,b,align,1);
}
inline void panelAt(juce::Graphics& g,Rect b,const Palette& p,Role role=panel,float radius=5.f)
{
    g.setColour(colour(p,role)); g.fillRoundedRectangle(b.toFloat(),radius);
    g.setColour(colour(p,border)); g.drawRoundedRectangle(b.toFloat().reduced(.5f),radius,1.f);
}
class ThemeLook final : public juce::LookAndFeel_V4
{
public:
    void update(const Palette& p)
    {
        palette=p;
        setColour(juce::PopupMenu::backgroundColourId,colour(p,inset));
        setColour(juce::PopupMenu::textColourId,colour(p,value));
        setColour(juce::PopupMenu::highlightedBackgroundColourId,colour(p,panel));
        setColour(juce::PopupMenu::highlightedTextColourId,colour(p,value));
        setColour(juce::ComboBox::backgroundColourId,colour(p,inset));
        setColour(juce::ComboBox::outlineColourId,colour(p,border));
        setColour(juce::ComboBox::textColourId,colour(p,value));
        setColour(juce::ComboBox::arrowColourId,colour(p,text));
        setColour(juce::TextButton::buttonColourId,colour(p,inset));
        setColour(juce::TextButton::textColourOffId,colour(p,value));
        setColour(juce::ColourSelector::backgroundColourId,colour(p,panel));
        setColour(juce::ColourSelector::labelTextColourId,colour(p,value));
        setColour(juce::Slider::textBoxTextColourId,colour(p,value));
        setColour(juce::Slider::textBoxBackgroundColourId,colour(p,inset));
        setColour(juce::Slider::textBoxOutlineColourId,colour(p,border));
    }
    juce::Font getPopupMenuFont() override { return juce::LookAndFeel_V4::getPopupMenuFont(); }
    void drawPopupMenuBackground(juce::Graphics& g,int w,int h) override
    { g.fillAll(colour(palette,inset)); g.setColour(colour(palette,accent)); g.drawRect(0,0,w,h,1); }
private:
    Palette palette=factoryPalette();
};
// The colour selector owns the interactive sliders. Only its painted captions
// need a different font; preserve the native layout, colour maths and editing.
class ThemeColourSelector final : public juce::ColourSelector
{
public:
    explicit ThemeColourSelector(int flags) : juce::ColourSelector(flags) {}
    void paint(juce::Graphics& g) override
    {
        g.fillAll(findColour(juce::ColourSelector::backgroundColourId));
        for (int i=0; i<getNumChildComponents(); ++i)
            if (auto* slider = dynamic_cast<juce::Slider*>(getChildComponent(i)); slider != nullptr && slider->isVisible())
                textAt(g,slider->getName()+":",{0,slider->getY(),std::max(0,slider->getX()-8),slider->getHeight()},
                       findColour(juce::ColourSelector::labelTextColourId),12.5f,true,juce::Justification::centredRight);
    }
};

// Transparent hit target over the original native picker preview. The native
// preview remains visible at rest; the editor occupies its exact bounds only
// while editing. Paint the border above both states.
class ThemeHexPreview final : public juce::Component
{
public:
    std::function<void()> onEdit;
    void setOutline(juce::Colour c) { outline=c; repaint(); }
    void paintOverChildren(juce::Graphics& g) override
    { g.setColour(outline); g.drawRect(getLocalBounds(),1); }
    void mouseDown(const juce::MouseEvent& e) override
    { if(e.mods.isLeftButtonDown() && onEdit) onEdit(); }
private:
    juce::Colour outline;
};

// Exact SV-Sampler gear glyph, painted by the shared header button renderer.
inline void drawGearIcon(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    const auto c = bounds.getCentre();
    for (int i = 0; i < 8; ++i)
    {
        const auto a = i * juce::MathConstants<float>::twoPi / 8.f;
        g.drawLine(c.x + std::cos(a) * 6, c.y + std::sin(a) * 6,
                   c.x + std::cos(a) * 9, c.y + std::sin(a) * 9, 2.5f);
    }
    g.drawEllipse(c.x - 6, c.y - 6, 12, 12, 2);
    g.drawEllipse(c.x - 2, c.y - 2, 4, 4, 1.4f);
}

// SV-Sampler's 590 x 420 floating theme window, extracted from its canvas.
// Palette/file association belong to the processor; the UI and callbacks to the editor.
class ComponentThemeEditor final : public juce::Component, private juce::ChangeListener, private juce::ListBoxModel
{
public:
    ComponentThemeEditor(juce::Component& parent, Palette& colours, juce::File& associated,
                         juce::File settings, std::function<void()> changed,
                         std::function<void(const juce::String&)> status,
                         std::function<void(bool)> visibility)
        : anchor(parent), palette(colours), themeFile(associated), settingsDirectory(std::move(settings)),
          onChanged(std::move(changed)), onStatus(std::move(status)), onVisibility(std::move(visibility)),
          picker(juce::ColourSelector::showColourAtTop | juce::ColourSelector::showSliders | juce::ColourSelector::showColourspace)
    {
        look.update(palette); setLookAndFeel(&look);
        addAndMakeVisible(scaledControls);
        scaledControls.setInterceptsMouseClicks(false,true);
        scaledControls.addAndMakeVisible(roleList); scaledControls.addAndMakeVisible(picker);
        roleList.setModel(this); roleList.setRowHeight(26); roleList.setMultipleSelectionEnabled(false);
        roleList.updateContent();
        scaledControls.addAndMakeVisible(hexPreview);
        hexPreview.setMouseCursor(juce::MouseCursor::IBeamCursor);
        hexPreview.onEdit=[this] { beginHex(); };
        hexPreview.addChildComponent(hexEditor);
        hexEditor.setName("Hex colour");
        hexEditor.setMultiLine(false);
        hexEditor.setReturnKeyStartsNewLine(false);
        hexEditor.setSelectAllWhenFocused(true);
        hexEditor.setJustification(juce::Justification::centred);
        hexEditor.setFont(juce::Font(juce::FontOptions(14.f,juce::Font::bold)));
        hexEditor.setPopupMenuEnabled(true);
        hexEditor.onTextChange=[this] { applyHex(); };
        hexEditor.onReturnKey=[this] { finishHex(); };
        hexEditor.onEscapeKey=[this] { finishHex(); };
        hexEditor.onFocusLost=[this] { finishHex(); };
        roleList.selectRow(0);
        for(auto* b:{&resetOne,&resetAll,&saveDefault,&load,&save,&saveAs,&close}) scaledControls.addAndMakeVisible(*b);
        picker.addChangeListener(this);
        resetOne.onClick=[this] { palette[selected()]=roles[selected()].factory; changedPalette(); };
        resetAll.onClick=[this] { palette=factoryPalette(); changedPalette(); };
        saveDefault.onClick=[this] { report(writeTheme(settingsDirectory.getChildFile("Theme.xml"),palette)?"Default colours saved for new instances.":"Unable to save default colours."); };
        load.onClick=[this] { showThemeMenu(); }; save.onClick=[this] { saveFile(false); }; saveAs.onClick=[this] { saveFile(true); };
        close.onClick=[this] { show(false); };
        setMouseClickGrabsKeyboardFocus(false); setSize(designWidth,designHeight); setVisible(false);
    }
    ~ComponentThemeEditor() override
    {
        closing=true;
        hexPreview.onEdit=nullptr;
        hexEditor.onTextChange=nullptr; hexEditor.onReturnKey=nullptr;
        hexEditor.onEscapeKey=nullptr; hexEditor.onFocusLost=nullptr;
        picker.removeChangeListener(this); roleList.setModel(nullptr);
        juce::PopupMenu::dismissAllActiveMenus(); chooser.reset();
        if(overwriteWindow) { overwriteWindow->exitModalState(0); overwriteWindow->setLookAndFeel(nullptr); overwriteWindow.reset(); }
        setVisible(false); setAlwaysOnTop(false); removeFromDesktop(); setLookAndFeel(nullptr);
    }
    void show(bool visible)
    {
        if(closing) return;
        if(visible && !isVisible())
        {
            setSize(juce::roundToInt(designWidth*zoomScale),juce::roundToInt(designHeight*zoomScale));
            setTopLeftPosition(anchor.getScreenBounds().getCentre()-juce::Point<int>(getWidth()/2,getHeight()/2));
            addToDesktop(juce::ComponentPeer::windowHasDropShadow | juce::ComponentPeer::windowIsTemporary);
            refresh(); setVisible(true); updateStacking(); toFront(true);
        }
        else if(!visible) { finishHex(); if(themeMenuOpen) juce::PopupMenu::dismissAllActiveMenus(); setVisible(false); setAlwaysOnTop(false); removeFromDesktop(); }
        if(onVisibility) onVisibility(visible);
    }
    void setZoomScale(float scale)
    {
        scale=juce::jlimit(.75f,3.f,scale);
        if(std::abs(scale-zoomScale)<.0001f) return;
        const auto centre=getBounds().getCentre();
        zoomScale=scale;
        setSize(juce::roundToInt(designWidth*zoomScale),juce::roundToInt(designHeight*zoomScale));
        if(isVisible()) setTopLeftPosition(centre-juce::Point<int>(getWidth()/2,getHeight()/2));
        resized(); repaint();
    }
    void setExternalDialogActive(bool activeDialog)
    {
        if (externalDialogActive == activeDialog) return;
        externalDialogActive = activeDialog;
        updateStacking();
    }
    void refresh(bool keepHexText=false)
    {
        look.update(palette);
        picker.setCurrentColour(juce::Colour(palette[selected()]),juce::dontSendNotification);
        const auto previewColour=juce::Colour(palette[selected()]);
        const auto ink=previewColour.contrasting();
        auto outline=colour(palette,border);
        if(std::abs(outline.getPerceivedBrightness()-previewColour.getPerceivedBrightness())<.12f)
            outline=previewColour.interpolatedWith(ink,.25f);
        hexPreview.setOutline(outline);
        hexEditor.setColour(juce::TextEditor::backgroundColourId,previewColour);
        hexEditor.applyColourToAllText(ink);
        hexEditor.setColour(juce::TextEditor::outlineColourId,juce::Colours::transparentBlack);
        hexEditor.setColour(juce::TextEditor::focusedOutlineColourId,juce::Colours::transparentBlack);
        hexEditor.setColour(juce::TextEditor::highlightColourId,ink.withAlpha(.25f));
        hexEditor.setColour(juce::TextEditor::highlightedTextColourId,ink);
        hexEditor.setColour(juce::CaretComponent::caretColourId,ink);
        if(!keepHexText) normaliseHex();
        roleList.setColour(juce::ListBox::backgroundColourId,colour(palette,inset));
        for(int row=0;row<getNumRows();++row) roleList.repaintRow(row);
        repaint(); picker.repaint();
        for(auto* b:{&resetOne,&resetAll,&saveDefault,&load,&save,&saveAs,&close}) b->repaint();
    }
    void paint(juce::Graphics& g) override
    {
        g.addTransform(juce::AffineTransform::scale(zoomScale));
        panelAt(g,{0,0,designWidth,designHeight},palette,panel,6.f);
        textAt(g,"THEME EDITOR",{12,4,220,25},colour(palette,value),13,true,juce::Justification::centredLeft);
        textAt(g,"COMPONENTS",{12,34,224,15},colour(palette,text),10,true,juce::Justification::centredLeft);
        panelAt(g,{246,30,340,386},palette,panel,4.f);
        textAt(g,roles[selected()].title,{258,34,316,30},colour(palette,value),13,true,juce::Justification::centredLeft);
    }
    void resized() override
    {
        scaledControls.setTransform(juce::AffineTransform());
        scaledControls.setBounds(0,0,designWidth,designHeight);
        scaledControls.setTransform(juce::AffineTransform::scale(zoomScale));
        roleList.setBounds(12,51,224,357); picker.setBounds(254,74,324,264);
        // Native ColourSelector uses a 4 px inset and a 30 px preview at this size.
        hexPreview.setBounds(258,78,316,30);
        hexEditor.setBounds(hexPreview.getLocalBounds());
        resetOne.setBounds(258,348,100,27); resetAll.setBounds(364,348,86,27); saveDefault.setBounds(456,348,118,27);
        load.setBounds(258,381,74,27); save.setBounds(338,381,74,27); saveAs.setBounds(418,381,76,27); close.setBounds(500,381,74,27);
    }
private:
    void mouseMove(const juce::MouseEvent& e) override { setMouseCursor(static_cast<float>(e.getPosition().y)<30.f*zoomScale?juce::MouseCursor::DraggingHandCursor:juce::MouseCursor::NormalCursor); }
    void mouseEnter(const juce::MouseEvent& e) override { mouseMove(e); }
    void mouseExit(const juce::MouseEvent&) override { if(!moving) setMouseCursor(juce::MouseCursor::NormalCursor); }
    void mouseDown(const juce::MouseEvent& e) override { moving=e.mods.isLeftButtonDown() && static_cast<float>(e.getPosition().y)<30.f*zoomScale; if(moving) { dragOffset=e.getPosition(); toFront(false); } }
    void mouseDrag(const juce::MouseEvent& e) override { if(moving) setTopLeftPosition(e.getScreenPosition()-dragOffset); }
    void mouseUp(const juce::MouseEvent& e) override { moving=false; mouseMove(e); }
    int getNumRows() override { return static_cast<int>(count); }
    void paintListBoxItem(int row,juce::Graphics& g,int w,int h,bool selectedRow) override
    {
        if(!juce::isPositiveAndBelow(row,getNumRows())) return;
        const auto i=static_cast<std::size_t>(row);
        if(selectedRow) { g.setColour(colour(palette,accent).withAlpha(.20f)); g.fillRect(0,0,w,h); }
        const auto swatchY=(static_cast<float>(h)-16.f)*.5f;
        g.setColour(juce::Colour(palette[i])); g.fillRoundedRectangle(5.f,swatchY,16.f,16.f,3.f);
        g.setColour(colour(palette,border)); g.drawRoundedRectangle(5.f,swatchY,16.f,16.f,3.f,1.f);
        // A one-pixel optical lift aligns the bold glyphs with the centred swatch.
        textAt(g,roles[i].title,{27,-1,w-31,h},colour(palette,value),12.5f,true,juce::Justification::centredLeft);
    }
    void listBoxItemClicked(int row,const juce::MouseEvent& e) override
    {
        if(!e.mods.isPopupMenu() || !juce::isPositiveAndBelow(row,getNumRows())) return;
        const auto target=static_cast<std::size_t>(row); juce::PopupMenu menu; menu.setLookAndFeel(&look);
        menu.addItem(1,"Copy"); menu.addItem(2,"Paste",copiedColour.has_value());
        juce::Component::SafePointer<ComponentThemeEditor> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&roleList).withTargetScreenArea(Rect(e.getScreenPosition().x,e.getScreenPosition().y,1,1)),[safe,target](int result) mutable
        {
            if(safe==nullptr || safe->closing || !safe->isVisible()) return;
            if(result==1) safe->copiedColour=safe->palette[target];
            else if(result==2 && safe->copiedColour) { safe->palette[target]=*safe->copiedColour; safe->roleList.selectRow(static_cast<int>(target)); safe->changedPalette(); }
        });
    }
    void selectedRowsChanged(int) override { finishHex(); refresh(); }
    std::size_t selected() const { return static_cast<std::size_t>(juce::jlimit(0,static_cast<int>(count)-1,roleList.getSelectedRow())); }
    void changeListenerCallback(juce::ChangeBroadcaster*) override
    { if(isVisible()) { palette[selected()]=opaque(picker.getCurrentColour().getARGB()); changedPalette(); } }
    void changedPalette() { if(onChanged) onChanged(); refresh(); }
    void beginHex()
    {
        if(closing || !isVisible() || hexEditor.isVisible()) return;
        editingRole=selected();
        normaliseHex();
        hexEditor.setVisible(true);
        hexEditor.grabKeyboardFocus();
        hexEditor.selectAll();
    }
    void finishHex()
    {
        if(closing || !hexEditor.isVisible()) return;
        applyHex();
        hexEditor.setVisible(false);
        normaliseHex();
    }
    void normaliseHex()
    {
        if(closing) return;
        hexEditor.setText(juce::Colour(palette[selected()]).toDisplayString(false).toUpperCase(),false);
    }
    void applyHex()
    {
        if(closing || !isVisible() || !hexEditor.isVisible() || editingRole!=selected()) return;
        const auto parsed=parseThemeHex(hexEditor.getText().trim().toStdString());
        if(!parsed || *parsed==palette[selected()]) return;
        palette[selected()]=*parsed;
        if(onChanged) onChanged();
        // Do not rewrite the field or move the caret while typing/pasting.
        refresh(true);
    }
    void report(const juce::String& status) { if(onStatus) onStatus("THEME | "+status); }
    void updateStacking()
    {
        if(closing || !isVisible()) return;
        const bool keepAbove=!chooser && !overwriteWindow && !externalDialogActive && !themeMenuOpen;
        setAlwaysOnTop(keepAbove); if(keepAbove) toFront(false);
    }
    void loadFile(const juce::File& file)
    {
        Palette next{};
        if(readTheme(file,next)) { palette=next; themeFile=file; changedPalette(); report("Loaded "+file.getFileName()); }
        else report("Invalid or unreadable file; current colours unchanged.");
    }
    void commitFile(const juce::File& file)
    {
        if(writeTheme(file,palette)) { themeFile=file; report("Saved "+file.getFileName()); }
        else report("Unable to save file.");
    }
    void confirmSave(juce::File file, bool confirmEvenIfMissing=false)
    {
        if(closing || overwriteWindow || file==juce::File{}) return;
        file=file.withFileExtension(".xml");
        if(!file.exists() && !confirmEvenIfMissing) { commitFile(file); return; }
        if(file.exists() && !file.existsAsFile()) { report("The destination is not a file."); return; }
        const bool replacing=file.existsAsFile();
        overwriteWindow=std::make_unique<juce::AlertWindow>(replacing?"Overwrite Theme?":"Save Theme?",
            (replacing?juce::String("Replace the existing file '"):juce::String("Save the current theme as '"))+file.getFileName()+"'?",juce::AlertWindow::WarningIcon,this);
        overwriteWindow->setLookAndFeel(&look);
        overwriteWindow->addButton("Cancel",0,juce::KeyPress(juce::KeyPress::escapeKey,0,0)); overwriteWindow->addButton(replacing?"Overwrite":"Save",1);
        updateStacking();
        juce::Component::SafePointer<ComponentThemeEditor> safe(this);
        overwriteWindow->enterModalState(true,juce::ModalCallbackFunction::create([safe,file](int result) mutable
        {
            if(safe==nullptr || safe->closing || !safe->overwriteWindow) return;
            safe->overwriteWindow->setLookAndFeel(nullptr); safe->overwriteWindow.reset();
            if(result==1) safe->commitFile(file);
            safe->updateStacking();
        }),false);
    }
    // A fresh, sorted tree on every opening; folders with no XML files are omitted.
    // Skip symbolic links to avoid recursive directory cycles.
    static void appendThemes(juce::PopupMenu& menu, const juce::File& folder,
                             juce::Array<juce::File>& files, const juce::File& selectedFile)
    {
        juce::Array<juce::File> directories, documents;
        folder.findChildFiles(directories,juce::File::findDirectories,false);
        folder.findChildFiles(documents,juce::File::findFiles,false);
        struct ByName
        {
            int compareElements(const juce::File& lhs,const juce::File& rhs) const
            { return lhs.getFileName().compareIgnoreCase(rhs.getFileName()); }
        } byName;
        directories.sort(byName); documents.sort(byName);
        for(const auto& directory:directories)
        {
            if(directory.isSymbolicLink()) continue;
            juce::PopupMenu submenu;
            const auto before=files.size();
            appendThemes(submenu,directory,files,selectedFile);
            if(files.size()>before) menu.addSubMenu(directory.getFileName(),submenu);
        }
        for(const auto& file:documents)
        {
            if(!file.hasFileExtension("xml")) continue;
            files.add(file);
            menu.addItem(files.size(),file.getFileNameWithoutExtension(),true,file==selectedFile);
        }
    }
    void showThemeMenu()
    {
        if(closing || chooser || overwriteWindow || externalDialogActive || themeMenuOpen) return;
        const auto folder=settingsDirectory.getParentDirectory().getChildFile("Themes");
        if(folder.createDirectory().failed()) { report("Unable to open the Themes folder."); return; }
        juce::Array<juce::File> files;
        juce::PopupMenu menu; menu.setLookAndFeel(&look);
        appendThemes(menu,folder,files,themeFile);
        if(files.isEmpty()) menu.addItem(1,"No XML themes found",false);
        themeMenuOpen=true; updateStacking();
        juce::Component::SafePointer<ComponentThemeEditor> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&load)
            .withTargetScreenArea(load.getScreenBounds()).withMinimumWidth(120),
            [safe,files](int result) mutable
            {
                if(safe==nullptr || safe->closing) return;
                safe->themeMenuOpen=false;
                if(safe->isVisible() && result>0 && result<=files.size()) safe->loadFile(files[result-1]);
                safe->updateStacking();
            });
    }
    void chooseSaveFile()
    {
        if(closing || chooser || overwriteWindow || externalDialogActive || themeMenuOpen) return;
        auto folder=settingsDirectory.getParentDirectory().getChildFile("Themes");
        if(folder.createDirectory().failed()) { report("Unable to create the Themes folder."); return; }
        if(themeFile!=juce::File{} && themeFile.getParentDirectory().isDirectory()) folder=themeFile.getParentDirectory();
        const auto initial=folder.getChildFile(themeFile!=juce::File{}?themeFile.getFileNameWithoutExtension()+".xml":"Theme.xml");
        chooser=std::make_unique<juce::FileChooser>("Save Theme",initial,"*.xml");
        updateStacking(); juce::Component::SafePointer<ComponentThemeEditor> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles,
            [safe](const juce::FileChooser& fc) mutable
            {
                const auto file=fc.getResult();
                juce::MessageManager::callAsync([safe,file]() mutable
                {
                    if(safe==nullptr || safe->closing) return;
                    safe->chooser.reset();
                    if(file!=juce::File{}) safe->confirmSave(file);
                    safe->updateStacking();
                });
            });
    }
    void saveFile(bool saveAsFile)
    {
        if(closing || chooser || overwriteWindow || externalDialogActive || themeMenuOpen) return;
        if(saveAsFile || themeFile==juce::File{}) chooseSaveFile();
        else confirmSave(themeFile,true);
    }
    juce::Component& anchor; Palette& palette; juce::File& themeFile; juce::File settingsDirectory;
    std::function<void()> onChanged; std::function<void(const juce::String&)> onStatus; std::function<void(bool)> onVisibility;
    static constexpr int designWidth=590,designHeight=420;
    float zoomScale=1.f;
    ThemeLook look;
    juce::Component scaledControls;
    juce::ListBox roleList; ThemeColourSelector picker; ThemeHexPreview hexPreview; juce::TextEditor hexEditor;
    std::size_t editingRole=0;
    std::optional<std::uint32_t> copiedColour;
    juce::TextButton resetOne{"Reset colour"},resetAll{"Reset all"},saveDefault{"Set as Default"},load{"Load"},save{"Save"},saveAs{"Save As"},close{"Close"};
    std::unique_ptr<juce::FileChooser> chooser; std::unique_ptr<juce::AlertWindow> overwriteWindow;
    bool moving=false,closing=false,externalDialogActive=false,themeMenuOpen=false; juce::Point<int> dragOffset;
};
}

#include "LyricEditorWindow.h"
#include "Theme.h"

namespace
{
    class DraftTextEditor final : public juce::TextEditor
    {
    public:
        void importLines(const juce::String& lines, bool replace)
        {
            newTransaction();
            if (replace)
                selectAll();
            else
                moveCaretToEnd();
            insertTextAtCaret(lines);
            newTransaction();
        }
    };

    class LyricCellDialog final : public juce::AlertWindow
    {
    public:
        LyricCellDialog(const juce::String& title, const juce::String& value, bool chord, juce::Component* parent)
            : AlertWindow(title, chord ? "Enter a chord symbol, such as Am7 or G/B."
                                      : "Each line appears separately in the Arrange Lyrics lane.",
                          juce::MessageBoxIconType::NoIcon, parent)
        {
            editor.setSize(420, chord ? 29 : 115);
            editor.setFont(Theme::font(15));
            editor.setMultiLine(!chord, !chord);
            editor.setReturnKeyStartsNewLine(!chord);
            editor.setEscapeAndReturnKeysConsumed(false);
            editor.setText(value, false);
            if (chord)
                editor.setSelectAllWhenFocused(true);
            addCustomComponent(&editor);
            addButton("Apply", 1, chord ? juce::KeyPress(juce::KeyPress::returnKey) : juce::KeyPress());
            addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        }

        ~LyricCellDialog() override { removeCustomComponent(0); }
        juce::TextEditor editor;
    };

    class LyricGrid final : public juce::Component, private juce::TableListBoxModel
    {
    public:
        explicit LyricGrid(Project& p) : project(p)
        {
            table.setModel(this);
            table.setRowHeight(27);
            table.getHeader().addColumn("Bar / Beat", 1, 100, 90, 130, juce::TableHeaderComponent::visible);
            table.getHeader().addColumn("Chord", 2, 108, 80, 180, juce::TableHeaderComponent::visible);
            table.getHeader().addColumn("Lyrics", 3, 360, 100, -1, juce::TableHeaderComponent::visible);
            table.setHeaderHeight(26);
            table.setColour(juce::ListBox::backgroundColourId, Theme::panel);
            addAndMakeVisible(table);
            for (auto* button : { &previous, &next, &atPlayhead })
                addAndMakeVisible(*button);
            addAndMakeVisible(pageLabel);
            previous.onClick = [this] { showPage(firstBar - barsPerPage); };
            next.onClick = [this] { showPage(firstBar + barsPerPage); };
            atPlayhead.onClick = [this]
            {
                auto& edit = project.getEdit();
                const auto position = project.lyricPosition(edit.tempoSequence.toBeats(edit.getTransport().getPosition()));
                showPage(position.bars);
            };
        }

        ~LyricGrid() override { table.setModel(nullptr); }

        void refresh(bool newDocument = false)
        {
            if (newDocument)
                firstBar = 0;

            const auto& tempo = project.getEdit().tempoSequence;
            std::map<te::BeatPosition, Project::LyricSheetRow> visible;
            for (auto row : project.lyricSheetRows())
            {
                const int bar = project.lyricPosition(row.beat).bars;
                if (bar >= firstBar && bar < firstBar + barsPerPage)
                    visible.emplace(row.beat, std::move(row));
            }
            const auto tolerance = te::BeatDuration::fromBeats(1.0e-7);
            for (int bar = firstBar; bar < firstBar + barsPerPage; ++bar)
            {
                const auto start = tempo.toBeats({ bar, {} });
                const int beats = project.lyricPosition(start).numerator;
                for (int beatInBar = 0; beatInBar < beats; ++beatInBar)
                {
                    const auto beat = tempo.toBeats({ bar, te::BeatDuration::fromBeats(beatInBar) });
                    if (project.lyricPosition(beat).bars != bar)
                        continue;
                    const auto nearby = visible.lower_bound(beat - tolerance);
                    if (nearby == visible.end() || nearby->first > beat + tolerance)
                        visible.emplace(beat, Project::LyricSheetRow { beat, {}, {} });
                }
            }
            rows.clear();
            for (auto& [beat, row] : visible)
                rows.push_back(std::move(row));
            table.updateContent();
            table.repaint();
            if (newDocument)
                table.deselectAllRows();
            pageLabel.setText("Bars " + juce::String(firstBar + 1) + "-" + juce::String(firstBar + barsPerPage),
                              juce::dontSendNotification);
            previous.setEnabled(firstBar > 0);
        }

        void resized() override
        {
            auto bounds = getLocalBounds();
            auto navigation = bounds.removeFromBottom(29);
            previous.setBounds(navigation.removeFromLeft(84).reduced(0, 2));
            pageLabel.setBounds(navigation.removeFromLeft(102).reduced(6, 0));
            next.setBounds(navigation.removeFromLeft(84).reduced(0, 2));
            atPlayhead.setBounds(navigation.removeFromRight(132).reduced(0, 2));
            bounds.removeFromBottom(5);
            table.setBounds(bounds);
            auto& header = table.getHeader();
            header.setColumnWidth(3, juce::jmax(100, table.getViewport()->getMaximumVisibleWidth()
                                                      - header.getColumnWidth(1) - header.getColumnWidth(2)));
        }

    private:
        static constexpr int barsPerPage = 4;

        void showPage(int bar)
        {
            firstBar = juce::jmax(0, bar) / barsPerPage * barsPerPage;
            table.deselectAllRows();
            table.getViewport()->setViewPosition(0, 0);
            refresh();
        }

        int getNumRows() override { return static_cast<int>(rows.size()); }

        void paintRowBackground(juce::Graphics& g, int row, int, int, bool selected) override
        {
            g.fillAll(selected ? Theme::accent.withAlpha(0.22f) : row % 2 == 0 ? Theme::panelLight : Theme::panel);
        }

        void paintCell(juce::Graphics& g, int row, int column, int width, int height, bool) override
        {
            if (!juce::isPositiveAndBelow(row, getNumRows()))
                return;
            const auto& value = rows[static_cast<size_t>(row)];
            g.setColour(Theme::textDim.withAlpha(0.22f));
            g.fillRect(width - 1, 0, 1, height);
            g.setColour(column == 2 ? Theme::accent : Theme::text);
            g.setFont(Theme::font(13));
            const auto text = column == 1 ? positionLabel(value.beat)
                            : column == 2 ? value.chord : value.lyrics.joinIntoString("  /  ");
            g.drawText(text, 8, 0, width - 16, height, juce::Justification::centredLeft, true);
        }

        juce::String positionLabel(te::BeatPosition beat) const
        {
            const auto position = project.lyricPosition(beat);
            const auto withinBar = juce::String(position.beats.inBeats() + 1.0, 6)
                                       .trimCharactersAtEnd("0").trimCharactersAtEnd(".");
            return juce::String(position.bars + 1) + " / " + withinBar;
        }

        void cellDoubleClicked(int row, int column, const juce::MouseEvent&) override { editCell(row, column); }
        void returnKeyPressed(int row) override { editCell(row, 3); }

        void editCell(int index, int column)
        {
            if (!juce::isPositiveAndBelow(index, getNumRows()))
                return;
            const auto row = rows[static_cast<size_t>(index)];
            const bool chord = column == 2;
            auto* dialog = new LyricCellDialog((chord ? "Chord at " : "Lyrics at ") + positionLabel(row.beat),
                chord ? row.chord : row.lyrics.joinIntoString("\n"), chord, this);
            const auto edit = project.getEdit().state;
            dialog->enterModalState(true, juce::ModalCallbackFunction::create(
                [safe = SafePointer<LyricGrid>(this), dialog, edit, beat = row.beat, chord](int result)
                {
                    if (safe == nullptr || result != 1 || safe->project.getEdit().state != edit)
                        return;
                    const auto value = dialog->editor.getText();
                    if (chord)
                        safe->project.setSongNote(Project::SongEntry::Chord, beat, value);
                    else
                        safe->project.setLyricsAtBeat(beat, value);
                    safe->refresh();
                }), true);
        }

        Project& project;
        juce::TableListBox table;
        juce::TextButton previous { "Previous" }, next { "Next" }, atPlayhead { "Go to Playhead" };
        juce::Label pageLabel;
        std::vector<Project::LyricSheetRow> rows;
        int firstBar = 0;
    };
}

class LyricEditor final : public juce::Component, private juce::DragAndDropContainer, private juce::Timer
{
public:
    explicit LyricEditor(Project& p) : project(p), handles(*this), grid(p)
    {
        hint.setColour(juce::Label::textColourId, Theme::textDim);
        hint.setFont(Theme::font(13));
        addAndMakeVisible(hint);

        text.setTitle("Lyric draft");
        text.setMultiLine(true, true);
        text.setReturnKeyStartsNewLine(true);
        text.setScrollbarsShown(true);
        text.setFont(Theme::font(16));
        text.setIndents(8, 6);
        text.setTextToShowWhenEmpty("Write your lyrics here...", Theme::textDim);
        text.onTextChange = [this] { draftChanged(); };
        addAndMakeVisible(text);
        addAndMakeVisible(handles);
        addAndMakeVisible(grid);
        for (auto* label : { &titleLabel, &artistLabel })
            addAndMakeVisible(*label);
        titleLabel.setText("Song title", juce::dontSendNotification);
        artistLabel.setText("Artist", juce::dontSendNotification);
        title.setTitle("Song title");
        artist.setTitle("Artist");
        title.onTextChange = [this] { if (document == project.getEdit().state) project.setSongTitle(title.getText()); };
        artist.onTextChange = [this] { if (document == project.getEdit().state) project.setArtist(artist.getText()); };
        addAndMakeVisible(title);
        addAndMakeVisible(artist);
        addAndMakeVisible(gridTab);
        addAndMakeVisible(draftTab);
        gridTab.onClick = [this] { showDraft(false); };
        draftTab.onClick = [this] { showDraft(true); };

        importButton.onClick = [this] { importTimeline(); };
        exportButton.onClick = [this] { exportSheet(); };
        addAndMakeVisible(importButton);
        addAndMakeVisible(exportButton);
        setSize(665, 515);
        showDraft(false);
        refreshProject();
    }

    void refreshProject()
    {
        const auto current = project.getEdit().state;
        const bool changed = document != current;
        importButton.setEnabled(!project.timelineLyricText().isEmpty());
        title.setTextToShowWhenEmpty(project.getName(), Theme::textDim);
        if (changed || !title.hasKeyboardFocus(true))
            title.setText(project.getSongTitle(), false);
        if (changed || !artist.hasKeyboardFocus(true))
            artist.setText(project.getArtist(), false);
        grid.refresh(changed);
        updateExportButton();
        if (!changed)
            return;
        document = current;
        text.clear();
        text.setText(project.getLyricDraft(), false);
        text.setCaretPosition(0);
        draftChanged();
    }

    void storeDraft()
    {
        if (document == project.getEdit().state)
            project.setLyricDraft(text.getText());
    }

    void resized() override
    {
        auto bounds = getLocalBounds().reduced(14);
        auto metadata = bounds.removeFromTop(27);
        titleLabel.setBounds(metadata.removeFromLeft(70));
        title.setBounds(metadata.removeFromLeft(metadata.getWidth() / 2).reduced(0, 1));
        metadata.removeFromLeft(12);
        artistLabel.setBounds(metadata.removeFromLeft(48));
        artist.setBounds(metadata.reduced(0, 1));
        bounds.removeFromTop(10);
        auto tabs = bounds.removeFromTop(27);
        gridTab.setBounds(tabs.removeFromLeft(106).withTrimmedRight(5));
        draftTab.setBounds(tabs.removeFromLeft(106).withTrimmedRight(5));
        hint.setBounds(bounds.removeFromTop(24));
        bounds.removeFromTop(6);
        auto footer = bounds.removeFromBottom(28);
        exportButton.setBounds(footer.removeFromRight(132));
        importButton.setBounds(footer.removeFromLeft(138));
        bounds.removeFromBottom(10);
        grid.setBounds(bounds);
        handles.setBounds(bounds.removeFromLeft(25));
        text.setBounds(bounds);
        handles.repaint();
    }

    void trackScroll(bool track)
    {
        if (track)
            startTimerHz(24);
        else
            stopTimer();
    }

private:
    void showDraft(bool show)
    {
        grid.setVisible(!show);
        text.setVisible(show);
        handles.setVisible(show);
        importButton.setVisible(show);
        gridTab.setToggleState(!show, juce::dontSendNotification);
        draftTab.setToggleState(show, juce::dontSendNotification);
        hint.setText(show ? "Drag a line's handle onto a beat in the Lyrics lane."
                          : "Double-click a chord or lyric cell to edit the Arrange lanes.",
                     juce::dontSendNotification);
    }

    void updateExportButton()
    {
        exportButton.setEnabled(project.getLyricDraft().trim().isNotEmpty() || !project.lyricSheetRows().empty());
    }

    class LineHandles final : public juce::Component
    {
    public:
        explicit LineHandles(LyricEditor& owner) : editor(owner)
        {
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(Theme::panelLight);
            visitVisibleLines([&](juce::Range<int>, juce::Rectangle<int> row)
            {
                g.setColour(Theme::textDim);
                for (int y = -4; y <= 4; y += 4)
                    for (int x = -3; x <= 1; x += 4)
                        g.fillEllipse(static_cast<float>(getWidth() / 2 + x),
                                      static_cast<float>(row.getCentreY() + y), 2.0f, 2.0f);
            });
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            pendingLine.clear();
            if (e.mods.isPopupMenu() || !e.mods.isLeftButtonDown())
                return;
            visitVisibleLines([&](juce::Range<int> line, juce::Rectangle<int> row)
            {
                if (row.contains(e.getPosition()))
                    pendingLine = editor.draft.substring(line.getStart(), line.getEnd()).trim();
            });
        }

        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (pendingLine.isEmpty() || !e.mouseWasDraggedSinceMouseDown())
                return;
            auto line = std::exchange(pendingLine, {});
            const auto font = Theme::font(14);
            const int width = juce::jlimit(70, 340, juce::roundToInt(juce::GlyphArrangement::getStringWidth(font, line)) + 20);
            juce::Image image(juce::Image::ARGB, width, 26, true);
            juce::Graphics g(image);
            g.setColour(Theme::accent.withAlpha(0.9f));
            g.fillRoundedRectangle(image.getBounds().toFloat(), 4);
            g.setFont(font);
            g.setColour(Theme::bg);
            g.drawText(line, image.getBounds().reduced(8, 0), juce::Justification::centredLeft, true);
            editor.startDragging(juce::var(new LyricLineDrag(editor.document, line)), this,
                                 juce::ScaledImage(image), true, nullptr, &e.source);
        }

    private:
        template <typename Visit>
        void visitVisibleLines(Visit&& visit)
        {
            const auto firstChar = editor.text.getTextIndexAt(0, 0);
            const auto& ranges = editor.lines;
            auto it = std::upper_bound(ranges.begin(), ranges.end(), firstChar,
                                       [](int index, const auto& range) { return index < range.getStart(); });
            if (it != ranges.begin())
                --it;
            for (; it != ranges.end(); ++it)
            {
                if (it->isEmpty())
                    continue;
                const auto caret = editor.text.getCaretRectangleForCharIndex(it->getStart());
                if (caret.getY() >= getHeight())
                    break;
                if (caret.getBottom() > 0 && editor.draft.substring(it->getStart(), it->getEnd()).trim().isNotEmpty())
                    visit(*it, juce::Rectangle<int>(0, caret.getY(), getWidth(), caret.getHeight()));
            }
        }

        LyricEditor& editor;
        juce::String pendingLine;
    };

    void timerCallback() override
    {
        const int y = text.getCaretRectangleForCharIndex(0).getY();
        if (y != firstLineY)
        {
            firstLineY = y;
            handles.repaint();
        }
    }

    void draftChanged()
    {
        storeDraft();
        draft = text.getText();
        lines.clear();
        int start = 0, end = 0;
        for (auto ch = draft.getCharPointer(); !ch.isEmpty(); ++end)
            if (ch.getAndAdvance() == '\n')
            {
                lines.emplace_back(start, end);
                start = end + 1;
            }
        lines.emplace_back(start, end);
        updateExportButton();
        handles.repaint();
    }

    void importTimeline()
    {
        const auto timeline = project.timelineLyricText();
        if (timeline.isEmpty())
            return;
        if (text.getText().isEmpty())
        {
            text.importLines(timeline, false);
            draftChanged();
            return;
        }

        const auto savedDocument = document;
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::QuestionIcon)
            .withTitle("Import Timeline Lyrics")
            .withMessage("Add all timeline lyrics after the draft, or use them to replace it.")
            .withButton("Append", 1).withButton("Replace", 2).withButton("Cancel", 0)
            .withAssociatedComponent(this),
            [safe = SafePointer<LyricEditor>(this), savedDocument, timeline](int result)
            {
                if (safe == nullptr || (result != 1 && result != 2) || safe->document != savedDocument)
                    return;
                const auto current = safe->text.getText();
                const auto gap = current.endsWith("\n\n") ? "" : current.endsWithChar('\n') ? "\n" : "\n\n";
                safe->text.importLines(result == 1 ? gap + timeline : timeline, result == 2);
                safe->draftChanged();
            });
    }

    void exportSheet()
    {
        storeDraft();
        const auto sheet = project.lyricSheetText();
        const auto songTitle = project.getSongTitle();
        const auto suggested = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            .getChildFile(juce::File::createLegalFileName(songTitle.isEmpty() ? project.getName() : songTitle) + " - Lyrics.txt");
        chooser = std::make_unique<juce::FileChooser>("Export lyric sheet", suggested, "*.txt", true, false, this);
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                 | juce::FileBrowserComponent::warnAboutOverwriting,
            [safe = SafePointer<LyricEditor>(this), sheet](const juce::FileChooser& fc)
            {
                const auto chosen = fc.getResult();
                if (safe == nullptr || chosen == juce::File())
                    return;
                const auto target = chosen.hasFileExtension("txt") ? chosen : chosen.withFileExtension("txt");
                const auto save = [target, sheet]
                {
                    if (target.replaceWithText(sheet, false, false, "\n"))
                        target.revealToUser();
                    else
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                            "Couldn't export lyrics", "The lyric sheet could not be saved to " + target.getFullPathName());
                };
                if (target != chosen && target.existsAsFile())
                {
                    juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                        .withIconType(juce::MessageBoxIconType::WarningIcon)
                        .withTitle("Replace lyric sheet?")
                        .withMessage(target.getFileName() + " already exists.")
                        .withButton("Replace", 1).withButton("Cancel", 0)
                        .withAssociatedComponent(safe.getComponent()),
                        [save](int result) { if (result == 1) save(); });
                }
                else
                    save();
            });
    }

    Project& project;
    juce::ValueTree document;
    DraftTextEditor text;
    LineHandles handles;
    LyricGrid grid;
    juce::TextEditor title, artist;
    juce::Label titleLabel, artistLabel;
    juce::Label hint;
    juce::TextButton gridTab { "Bar Grid" }, draftTab { "Lyric Draft" };
    juce::TextButton importButton { "Import Timeline..." }, exportButton { "Export Text..." };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String draft;
    std::vector<juce::Range<int>> lines;
    int firstLineY = 0;
};

LyricEditorWindow::LyricEditorWindow(Project& project, juce::Rectangle<int> anchor)
    : DocumentWindow("Lyric Editor", Theme::panel, closeButton)
{
    setUsingNativeTitleBar(true);
    setAlwaysOnTop(true);
    editor = new LyricEditor(project);
    setContentOwned(editor, true);
    setResizable(true, false);
    setResizeLimits(510, 320, 1100, 1000);
    centreAroundComponent(nullptr, getWidth(), getHeight());
    if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(anchor))
    {
        const auto screen = display->userBounds.toNearestInt();
        const int x = juce::jlimit(screen.getX(), juce::jmax(screen.getX(), screen.getRight() - getWidth()), anchor.getX());
        const int y = juce::jlimit(screen.getY(), juce::jmax(screen.getY(), screen.getBottom() - getHeight()), anchor.getBottom() + 16);
        setTopLeftPosition(x, y);
    }
}

void LyricEditorWindow::refreshProject()
{
    editor->refreshProject();
}

void LyricEditorWindow::visibilityChanged()
{
    DocumentWindow::visibilityChanged();
    if (editor != nullptr)
        editor->trackScroll(isVisible());
}

void LyricEditorWindow::closeButtonPressed()
{
    editor->storeDraft();
    setVisible(false);
}

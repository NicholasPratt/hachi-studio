#pragma once

#include "../Audio/ExportAnalysis.h"
#include "Theme.h"

class ExportReview final : public juce::Component
{
public:
    struct File
    {
        juce::File path;
        std::optional<ExportAnalysis> analysis;
    };

    explicit ExportReview(std::vector<File>);
    static void runRender(const juce::String& filename, ExportRenderPreview&, const std::function<void()>& work);
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    const File& selected() const;

    std::vector<File> files;
    juce::ComboBox fileList;
    juce::TextButton reveal { "Show File" }, done { "Done" };
};

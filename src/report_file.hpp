// Launcher - src/report_file.hpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#pragma once

#include "launcher/jmd_files.hpp"

namespace launcher::app {

// A generated report is unpublished until finish(). An abandoned report is
// discarded through the handle that created it, even if formatting failed.
class ReportFile final {
public:
    ReportFile();
    ReportFile(const std::filesystem::path& directory, std::wstring prefix);
    ~ReportFile();

    const std::filesystem::path& path() const noexcept { return file_.path; }
    void write(std::string_view bytes);
    void write_sanitized(std::string_view text);
    [[nodiscard]] std::filesystem::path finish();

private:
    jmd::OpenedFile file_;
};

} // namespace launcher::app

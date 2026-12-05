#pragma once
#include <string>
namespace omaroom::crashlog {
// Called outside handlers. Log records must already be redacted and unbuffered.
bool install(const std::string& logPath, const std::string& directory);
void uninstall();
void sdk_status(int status, int result) noexcept;
void state(int uiState) noexcept;
}

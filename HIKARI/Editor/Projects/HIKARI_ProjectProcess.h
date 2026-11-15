#pragma once

#include <Windows.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace HIKARI::EDITOR::PROJECT_PROCESS {

void AppendWindowsArgument(std::wstring& commandLine, std::wstring_view argument);

std::string MakeWindowsError(std::string_view action, unsigned long error);

// extraCreationFlags は CreateProcessW の旗に足す（コンソールの窓を出さない CREATE_NO_WINDOW など）。
bool LaunchProcess(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
                   const std::filesystem::path& workingDirectory, std::string_view action, std::string& outMessage,
                   HANDLE* outProcess = nullptr, DWORD extraCreationFlags = 0u);

} // namespace HIKARI::EDITOR::PROJECT_PROCESS

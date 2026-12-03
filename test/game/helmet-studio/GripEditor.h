#pragma once
#include <nlohmann/json.hpp>
namespace HelmetStudio
{
using Json = nlohmann::json;
void InstallEditor();
void EnsureStudioCamera(unsigned studio);
void EditorMode(unsigned studio, int mode);
Json GripCommand(unsigned studio, Json command);
void StopPreview();
void WatchCarried(unsigned studio);
bool InspectingCarried();
bool StartPreview(unsigned studio, const std::string &node);
} // namespace HelmetStudio

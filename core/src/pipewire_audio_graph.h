#pragma once
#include <string>
#include <vector>
namespace zc::detail {
// Format only nodes belonging to pid and their port/link endpoints. SDK-free
// seam for the explicit computer-audio probe; never logs the full graph.
std::vector<std::string> describe_audio_graph(const std::string& json,unsigned pid);
}

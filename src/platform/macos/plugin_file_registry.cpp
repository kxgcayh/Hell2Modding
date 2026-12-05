#include <cctype>
#include <cstring>
#include <hades2/plugin_file_registry.hpp>

std::unordered_map<std::string, resolution_file_paths> additional_package_files;
std::unordered_map<std::string, std::string> additional_granny_files;
std::unordered_map<std::string, std::string> additional_map_files;
vo_file_registry additional_vo_files;
std::unordered_map<std::string, resolution_file_paths> additional_bik_files;
std::shared_mutex g_plugin_files_mutex;

#include "game_content.hpp"
#include "game_bindings.hpp"

#include <file_manager/file_manager.hpp>
#include <hades2/plugin_file_registry.hpp>
#include <hooks/hooking.hpp>
#include <lua/lua_manager.hpp>
#include <lua_extensions/bindings/paths_ext.hpp>
#include <lua_extensions/lua_module_ext.hpp>
#include <memory/module.hpp>
#include <sjson_overlay.hpp>
#include <string/string.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fnmatch.h>
#include <memory>
#include <unistd.h>
#include <utility>

extern std::unordered_map<std::string, std::string> additional_granny_files;
extern std::unordered_map<std::string, std::string> additional_map_files;

namespace
{
	namespace fs = std::filesystem;

	constexpr size_t path_capacity = 512;

	struct file_stream
	{
		const void* io;
		FILE* file;
		std::byte backend[16];
		int64_t size;
		uint32_t mode;
		uint32_t padding;
	};
	static_assert(sizeof(file_stream) == 0x30 && offsetof(file_stream, io) == 0 &&
	              offsetof(file_stream, file) == 8 && offsetof(file_stream, size) == 0x20 &&
	              offsetof(file_stream, mode) == 0x28);

	struct string_heap
	{
		char* data;
		size_t length;
		size_t capacity;
	};
	struct alignas(8) game_string
	{
		std::array<char, 24> bytes;

		bool on_heap() const { return (static_cast<unsigned char>(bytes.back()) & 0x80) != 0; }

		string_heap heap() const
		{
			string_heap value;
			std::memcpy(&value, bytes.data(), sizeof(value));
			return value;
		}

		std::string_view view() const
		{
			if (on_heap())
			{
				const auto value = heap();
				return {value.data, value.length};
			}
			return {bytes.data(), bytes.size() - 1 - static_cast<unsigned char>(bytes.back())};
		}
	};

	struct game_vector
	{
		game_string* begin;
		game_string* end;
		game_string* capacity;
	};
	static_assert(sizeof(game_string) == 0x18 && alignof(game_string) == 8 &&
	              sizeof(string_heap) == 0x18 && offsetof(string_heap, length) == 8 && offsetof(string_heap, capacity) == 0x10);
	static_assert(sizeof(game_vector) == 0x18 && offsetof(game_vector, begin) == 0 &&
	              offsetof(game_vector, end) == 8 && offsetof(game_vector, capacity) == 0x10);

	using append_path_fn = void (*)(const char*, const char*, char*);
	using enumerate_fn = void (*)(uint32_t, const char*, const char*, game_vector*);
	using open_fn = bool (*)(void*, uint32_t, const char*, uint32_t, file_stream*);
	using insert_fn = void (*)(game_vector*, game_string*);
	using close_lua_fn = void (*)(lua_State*);

	void* append_target;
	void* enumerate_target;
	void* open_target;
	void* close_lua_target;
	insert_fn insert_string;
	const void* system_io;
	bool redirect_ready;
	bool enumerate_ready;
	bool callbacks_ready;

	thread_local std::string_view audio_path;
	thread_local std::string* enumeration_path;
	thread_local bool applying_sjson;

	struct open_path
	{
		std::string_view component;
		std::string assembled;
	};
	thread_local open_path* current_open_path;

	template<typename T>
	class scoped_value
	{
	public:
		scoped_value(T& slot, T next) : m_slot(slot), m_previous(std::exchange(slot, next)) {}
		~scoped_value() { m_slot = m_previous; }

	private:
		T& m_slot;
		T m_previous;
	};

	std::string content_relative(std::string_view path)
	{
		const auto normalized = sjson_overlay::normalize_path(std::string(path));
		const auto lower = big::string::to_lower(normalized);
		if (lower.starts_with("content/"))
		{
			return normalized.substr(8);
		}
		const auto marker = lower.rfind("/content/");
		return marker == std::string::npos ? std::string{} : normalized.substr(marker + 9);
	}

	void scan_plugin_data()
	{
		static std::once_flag scanned;
		std::call_once(scanned, []
		{
			try
			{
				const auto root = big::g_file_manager.get_project_folder("plugins_data").get_path();
				sjson_overlay::scan_all_plugin_content_directories(root);
				std::unique_lock lock(g_plugin_files_mutex);
				for (const auto& item : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied))
				{
					if (!item.is_regular_file())
					{
						continue;
					}
					const auto& path = item.path();
					const auto ext = path.extension().string();
					const auto name = path.filename().string();
					const auto full = path.string();
					fs::path vanilla;
					if (sjson_overlay::replaces_vanilla_file(full, vanilla))
					{
						LOG(WARNING) << "Skipping mod file with vanilla name: " << path;
						continue;
					}
					if (ext == ".pkg" || ext == ".pkg_manifest")
					{
						additional_package_files[name].add(path.parent_path().filename().string(), full);
					}
					else if (ext == ".gpk")
					{
						// Like the Windows startup scan, accept vanilla-named packs as model replacements.
						additional_granny_files.try_emplace(name, full);
					}
					else if (ext == ".map_text" || ext == ".thing_bin")
					{
						additional_map_files.try_emplace(name, full);
					}
					else if (ext == ".bik" || ext == ".bik_atlas")
					{
						additional_bik_files[name].add(path.parent_path().filename().string(), full);
					}
					else if (ext == ".fsb")
					{
						if (!validate_vo_bank_name(path.stem().string()))
						{
							LOG(WARNING) << "Skipping mod VO bank with unsupported casing: " << path;
							continue;
						}
						additional_vo_files.fsb_files.try_emplace(name, full);
						auto text = path;
						text.replace_extension(".txt");
						if (fs::is_regular_file(text))
						{
							additional_vo_files.txt_files.try_emplace(text.filename().string(), text.string());
						}
					}
				}
			}
			catch (const fs::filesystem_error& error)
			{
				LOG(ERROR) << "Could not scan mod content: " << error.what();
			}
		});
	}

	template<class Map>
	void select_path(const Map& files, const std::string& name, std::string& path)
	{
		if (const auto found = files.find(name); found != files.end())
		{
			path = found->second;
		}
	}

	// Mirrors Hell2Modding's Windows path hook in main.cpp:1902-2014.
	std::string redirect_content(const std::string& component, const char* assembled)
	{
		const auto extension = [](std::string_view name)
		{
			const auto dot = name.rfind('.');
			return dot == std::string_view::npos || dot + 1 == name.size() ? std::string_view{} : name.substr(dot);
		};
		const auto ext = extension(component);
		const auto separator = component.find_last_of("/\\");
		const auto leaf = separator == std::string::npos ? component : component.substr(separator + 1);
		std::string path;
		{
			const std::shared_lock lock(g_plugin_files_mutex);
			// The first match in registry iteration order wins, even if it has no resolved path.
			for (const auto& [filename, paths] : additional_package_files)
			{
				if (component.contains(filename) && ext == extension(filename))
				{
					path = paths.resolve(assembled);
					break;
				}
			}
			for (const auto& [filename, full_path] : additional_granny_files)
			{
				if (component == filename)
				{
					path = full_path;
					break;
				}
			}
			select_path(additional_map_files, component, path);
			if (leaf.ends_with(".fsb"))
			{
				select_path(additional_vo_files.fsb_files, leaf, path);
			}
			else if (leaf.ends_with(".txt"))
			{
				select_path(additional_vo_files.txt_files, leaf, path);
			}
			if (const auto found = additional_bik_files.find(leaf); found != additional_bik_files.end())
			{
				const auto& bik = found->second.resolve(path.empty() ? assembled : path.c_str());
				if (!bik.empty())
				{
					return bik;
				}
			}
		}
		const auto normalized = sjson_overlay::normalize_path(path.empty() ? assembled : path);
		const auto content = big::string::to_lower(normalized).rfind("content/");
		if (content != std::string::npos)
		{
			auto overlay = sjson_overlay::lookup_overlay_path(normalized.substr(content + 8));
			if (!overlay.empty())
			{
				return overlay;
			}
		}
		return path;
	}

	bool write_path(char* output, std::string_view path)
	{
		if (path.empty())
		{
			return false;
		}
		if (path.size() >= path_capacity)
		{
			LOG(WARNING) << "Mod content path exceeds the engine buffer: " << path;
			return false;
		}
		std::memcpy(output, path.data(), path.size());
		output[path.size()] = '\0';
		return true;
	}

	void hook_append_path(const char* base, const char* component, char* output)
	{
		const auto original = big::hooking::detour_hook_helper::get_original<append_path_fn>(append_target);
		try
		{
			if (component && output && *component && !audio_path.empty() && audio_path.find(component) != std::string_view::npos &&
			    write_path(output, audio_path))
			{
				LOG(DEBUG) << "Redirected audio bank component: " << component;
				return;
			}

			// Absolute paths received by FileStreamOpen already name the file to open.
			if (current_open_path && component && current_open_path->component == component && component[0] == '/' &&
			    write_path(output, component))
			{
				current_open_path->assembled = component;
#ifndef NDEBUG
				LOG(DEBUG) << "Redirected content component: " << component << " -> " << output;
#endif
				return;
			}

			original(base, component, output);
			if (enumeration_path)
			{
				if (enumeration_path->empty())
				{
					*enumeration_path = output;
				}
				return;
			}
			if (current_open_path && component && current_open_path->component == component)
			{
				current_open_path->assembled = output;
			}
			if (component && *component)
			{
				scan_plugin_data();
				if (write_path(output, redirect_content(component, output)))
				{
#ifndef NDEBUG
					LOG(DEBUG) << "Redirected content component: " << component << " -> " << output;
#endif
				}
			}
		}
		catch (const std::exception& error)
		{
			LOG(ERROR) << "Could not resolve mod content path: " << error.what();
			original(base, component, output);
		}
	}

	bool append_entry(game_vector& output, std::string_view entry)
	{
		game_string value{};
		if (entry.size() <= value.bytes.size() - 1)
		{
			std::memcpy(value.bytes.data(), entry.data(), entry.size());
			value.bytes.back() = static_cast<char>(value.bytes.size() - 1 - entry.size());
		}
		else
		{
			auto* data = static_cast<char*>(std::malloc(entry.size() + 1));
			if (!data)
			{
				LOG(ERROR) << "Could not allocate game file entry: " << entry;
				return false;
			}
			std::memcpy(data, entry.data(), entry.size());
			data[entry.size()] = '\0';
			const string_heap heap{data, entry.size(), entry.size() | (size_t{1} << 63)};
			std::memcpy(value.bytes.data(), &heap, sizeof(heap));
		}

		if (output.end != output.capacity)
		{
			std::memcpy(output.end++, &value, sizeof(value));
		}
		else
		{
			insert_string(&output, &value);
			if (value.on_heap())
			{
				std::free(value.heap().data);
			}
		}
		return true;
	}

	template<class Map>
	void collect_names(const Map& files, std::vector<std::string>& names)
	{
		for (const auto& [name, path] : files)
		{
			names.push_back(name);
		}
	}

	// Mirrors the Windows registry additions in main.cpp:2016-2275.
	void enumerate_mod_entries(const std::string& directory, const char* subdir, const char* extension, game_vector& output)
	{
		const auto logical = content_relative(directory);
		const auto lower = big::string::to_lower(logical);
		const auto prefix = subdir ? sjson_overlay::normalize_path(subdir) : std::string{};
		std::string pattern(extension);
		if (pattern.starts_with('.'))
		{
			pattern.insert(pattern.begin(), '*');
		}
		std::vector<std::string> names;
		{
			const std::shared_lock lock(g_plugin_files_mutex);
			if (lower.starts_with("packages"))
			{
				collect_names(additional_package_files, names);
			}
			else if (lower.starts_with("gr2"))
			{
				collect_names(additional_granny_files, names);
			}
			else if (lower == "maps" || lower == "maps/bin")
			{
				collect_names(additional_map_files, names);
			}
			else if (lower.ends_with("/vo"))
			{
				collect_names(additional_vo_files.fsb_files, names);
				collect_names(additional_vo_files.txt_files, names);
			}
			else if (lower.starts_with("movies/"))
			{
				collect_names(additional_bik_files, names);
			}
		}

		if (lower == "game" || lower.starts_with("game/"))
		{
			if (pattern == "*.sjson")
			{
				sjson_overlay::mark_directory_enumerated(logical, ".sjson");
			}
		}
		if (!logical.empty())
		{
			const std::shared_lock lock(sjson_overlay::g_overlay_mutex);
			for (const auto& [relative, absolute] : sjson_overlay::g_path_index)
			{
				const fs::path path(relative);
				if (big::string::to_lower(path.parent_path().string()) == lower)
				{
					names.push_back(path.filename().string());
				}
			}
		}

		std::unordered_set<std::string> existing;
		const bool granny_directory = lower.starts_with("gr2");
		const auto entry_key = [granny_directory](std::string_view entry)
		{
			// GR2 names also drive redirects, so an existing pack needs no extra listing entry.
			if (granny_directory)
			{
				auto name = big::string::to_lower(fs::path(sjson_overlay::normalize_path(std::string(entry))).filename().string());
				if (name.ends_with(".gpk"))
				{
					return name;
				}
			}
			return std::string(entry);
		};
		for (auto it = output.begin; it != output.end; ++it)
		{
			existing.emplace(entry_key(it->view()));
		}
		std::ranges::sort(names);
		for (const auto& name : names)
		{
			if (fnmatch(pattern.c_str(), name.c_str(), 0) != 0)
			{
				continue;
			}
			auto entry = prefix.empty() ? name : prefix + "/" + name;
			if (!existing.insert(entry_key(entry)).second || !append_entry(output, entry))
			{
				continue;
			}
#ifndef NDEBUG
			LOG(DEBUG) << "Appended content entry: directory=" << directory << ", subdir=" << prefix
			           << ", extension=" << extension << ", entry=" << entry;
#endif
		}
	}

	void hook_enumerate(uint32_t directory, const char* subdir, const char* extension, game_vector* output)
	{
		const auto original = big::hooking::detour_hook_helper::get_original<enumerate_fn>(enumerate_target);
		std::string assembled;
		{
			const scoped_value capture(enumeration_path, &assembled);
			original(directory, subdir, extension, output);
		}
		if (!extension || !*extension || !output || assembled.empty())
		{
			return;
		}
		try
		{
			scan_plugin_data();
			enumerate_mod_entries(assembled, subdir, extension, *output);
		}
		catch (const std::exception& error)
		{
			LOG(ERROR) << "Could not enumerate mod content: " << error.what();
		}
	}

	bool read_content(FILE* file, std::string& content)
	{
		const int fd = fileno(file);
		size_t offset = 0;
		while (offset < content.size())
		{
			const auto count = pread(fd, content.data() + offset, content.size() - offset, static_cast<off_t>(offset));
			if (count < 0 && errno == EINTR)
			{
				continue;
			}
			if (count <= 0)
			{
				return false;
			}
			offset += static_cast<size_t>(count);
		}
		return true;
	}

	void apply_sjson_callbacks(file_stream& stream, std::string path, const char* filename)
	{
		// ReadGameData opens its streams on the calling thread. The recursive
		// lock also covers a synchronous reload called from Lua.
		const std::scoped_lock lock(h2m::macos::lua_mutex());
		if (!big::g_lua_manager)
		{
			return;
		}

		if (path.empty())
		{
			std::array<char, PATH_MAX> physical{};
			if (stream.io != system_io || !stream.file || fcntl(fileno(stream.file), F_GETPATH, physical.data()) != 0)
			{
				LOG(WARNING) << "Skipping SJSON callbacks because the path could not be resolved: " << filename;
				return;
			}
			path = physical.data();
		}
		path = sjson_overlay::normalize_path(fs::absolute(path).string());

		std::vector<sol::protected_function> callbacks;
		for (const auto& module : big::g_lua_manager->m_modules)
		{
			for (const auto& callback : static_cast<big::lua_module_ext&>(*module).m_data_ext.m_on_sjson_game_data_read)
			{
				if (callback.m_is_string_read && path.contains(sjson_overlay::normalize_path(callback.m_file_path)))
				{
					callbacks.push_back(callback.m_callback);
				}
			}
		}
		if (callbacks.empty())
		{
			return;
		}
		if (applying_sjson)
		{
			LOG(WARNING) << "Skipping callbacks for a recursive SJSON read: " << path;
			return;
		}
		if (stream.io != system_io || !stream.file || stream.size < 0)
		{
			LOG(WARNING) << "Skipping SJSON callbacks for an unsupported stream: " << path;
			return;
		}

		std::string content(static_cast<size_t>(stream.size), '\0');
		if (!read_content(stream.file, content))
		{
			LOG(WARNING) << "Could not read SJSON for mod callbacks: " << path;
			return;
		}

		const scoped_value running(applying_sjson, true);
		bool changed = false;
		for (auto& callback : callbacks)
		{
			auto result = callback(path, content);
			if (result.valid() && result.get_type() == sol::type::string)
			{
				auto replacement = result.get<std::string>();
				changed |= replacement != content;
				content = std::move(replacement);
			}
		}
		if (!changed)
		{
			return;
		}

		std::unique_ptr<FILE, decltype(&std::fclose)> temporary(std::tmpfile(), std::fclose);
		if (!temporary || std::fwrite(content.data(), 1, content.size(), temporary.get()) != content.size() ||
		    std::fflush(temporary.get()) != 0 || std::fseek(temporary.get(), 0, SEEK_SET) != 0)
		{
			LOG(WARNING) << "Could not stage the modified SJSON: " << path;
			return;
		}

		std::fclose(stream.file);
		stream.file = temporary.release();
		stream.size = static_cast<int64_t>(content.size());
	}

	bool hook_open(void* io, uint32_t directory, const char* filename, uint32_t mode, file_stream* output)
	{
		const auto original = big::hooking::detour_hook_helper::get_original<open_fn>(open_target);
		if (!filename || (mode & 1u) == 0 || (mode & 6u) != 0)
		{
			return original(io, directory, filename, mode, output);
		}
		const bool sjson = std::string_view(filename).ends_with(".sjson");
		if (!sjson && filename[0] != '/')
		{
			return original(io, directory, filename, mode, output);
		}

		open_path path{filename, {}};
		bool opened;
		{
			const scoped_value capture(current_open_path, &path);
			opened = original(io, directory, filename, mode, output);
		}
		if (opened && callbacks_ready && sjson && output)
		{
			try
			{
				apply_sjson_callbacks(*output, std::move(path.assembled), filename);
			}
			catch (const std::exception& error)
			{
				LOG(WARNING) << "Could not apply SJSON callbacks to " << filename << ": " << error.what();
			}
		}
		return opened;
	}

	void hook_close_lua(lua_State* state)
	{
		const std::scoped_lock lock(h2m::macos::lua_mutex());
		big::hooking::detour_hook_helper::get_original<close_lua_fn>(close_lua_target)(state);
	}

	template<class Fn>
	bool install_hook(const char* name, void* target, Fn detour)
	{
		if (target)
		{
			big::hooking::detour_hook_helper::add(name, target, reinterpret_cast<void*>(detour));
			if (big::hooking::detour_hook_helper::is_enabled(target))
			{
				return true;
			}
		}
		LOG(ERROR) << name << " unavailable: missing symbol or detour failed";
		return false;
	}
}

namespace h2m::macos
{
	void install_content_hooks(const memory::module& game)
	{
		append_target = game.get_symbol("fsAppendPathComponent").as<void*>();
		redirect_ready = install_hook("Content path redirects", append_target, &hook_append_path);
		enumerate_target = game.get_symbol("_Z23fsGetFilesWithExtension17ResourceDirectoryPKcS1_RN5eastl6vectorINS2_12basic_stringIcNS2_15allocator_forgeEEES5_EE").as<void*>();
		insert_string = game.get_symbol("_ZN5eastl6vectorINS_12basic_stringIcNS_15allocator_forgeEEES2_E16DoInsertValueEndIJS3_EEEvDpOT_")
		                    .as<insert_fn>();
		enumerate_ready = install_hook("Mod content enumeration", redirect_ready && insert_string ? enumerate_target : nullptr, &hook_enumerate);

		system_io = game.get_symbol("_ZL13gSystemFileIO").as<const void*>();
		open_target = game.get_symbol("_ZL14FileStreamOpenP11IFileSystem17ResourceDirectoryPKc8FileModeP10FileStream").as<void*>();
		close_lua_target = game.get_symbol("lua_close").as<void*>();
		const bool stream_ready = install_hook("Mod file stream", system_io ? open_target : nullptr, &hook_open);
		callbacks_ready = stream_ready && install_hook("SJSON Lua lifetime guard", close_lua_target, &hook_close_lua);
	}

	bool content_redirects_ready() { return redirect_ready; }
	bool content_enumeration_ready() { return enumerate_ready; }
	bool sjson_callbacks_ready() { return callbacks_ready; }

	scoped_bank_path::scoped_bank_path(std::string_view path) : m_previous(std::exchange(audio_path, path)) {}
	scoped_bank_path::~scoped_bank_path() { audio_path = m_previous; }
}

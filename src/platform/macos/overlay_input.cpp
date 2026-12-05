#include "overlay_input.hpp"

#include <memory/byte_patch.hpp>
#include <memory/module.hpp>

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace
{
	// SDL 2's event union is 56 bytes on arm64. The game reads scancode at +16.
	constexpr uint32_t key_down = 0x300;
	constexpr uint32_t key_up = 0x301;
	constexpr uint32_t text_input = 0x303;
	constexpr uint32_t mouse_motion = 0x400;
	constexpr uint32_t mouse_wheel = 0x403;
	constexpr size_t scancode_count = 512;

	struct keyboard_event
	{
		uint32_t type;
		uint32_t timestamp;
		uint32_t window_id;
		uint8_t state;
		uint8_t repeat;
		uint16_t padding;
		int32_t scancode;
		int32_t symbol;
		uint16_t modifiers;
		uint16_t keysym_padding;
		uint32_t unused;
	};
	static_assert(sizeof(keyboard_event) == 32 && offsetof(keyboard_event, scancode) == 16);

	using poll_fn = int (*)(void*);
	using mouse_fn = uint32_t (*)(int*, int*);
	poll_fn original_poll;
	mouse_fn original_mouse;

	class input_filter
	{
	public:
		bool release_key(void* event)
		{
			for (size_t i = 0; i < m_down.size(); ++i)
			{
				if (m_down.test(i))
				{
					auto release = m_keys[i];
					release.type = key_up;
					release.state = 0;
					release.repeat = 0;
					std::memset(event, 0, 56);
					std::memcpy(event, &release, sizeof(release));
					m_down.reset(i);
					m_suppressed.set(i);
					return true;
				}
			}
			return false;
		}

		bool accepts(const void* event, h2m::macos::game_input_capture capture)
		{
			uint32_t type;
			std::memcpy(&type, event, sizeof(type));
			if (type != key_down && type != key_up)
			{
				return !(capture.keyboard && type > key_up && type <= text_input) &&
				       !(capture.mouse && type >= mouse_motion && type <= mouse_wheel);
			}

			keyboard_event key;
			std::memcpy(&key, event, sizeof(key));
			const auto index = static_cast<size_t>(key.scancode);
			if (index >= scancode_count)
			{
				return !capture.keyboard;
			}
			if (type == key_up)
			{
				const bool delivered = m_down.test(index);
				const bool suppressed = m_suppressed.test(index);
				m_down.reset(index);
				m_suppressed.reset(index);
				return delivered || (!capture.keyboard && !suppressed);
			}
			if (capture.keyboard)
			{
				m_suppressed.set(index);
				return false;
			}
			// A fresh key-down can arrive without an SDL key-up if Cocoa consumed it.
			if (m_suppressed.test(index) && key.repeat)
			{
				return false;
			}
			m_suppressed.reset(index);
			m_keys[index] = key;
			m_down.set(index);
			return true;
		}

		uint32_t mouse(uint32_t physical, int x, int y, int* out_x, int* out_y, bool capture)
		{
			m_suppressed_buttons &= physical;
			if (capture)
			{
				m_suppressed_buttons |= physical;
			}
			else
			{
				m_mouse_x = x;
				m_mouse_y = y;
			}
			if (out_x)
			{
				*out_x = m_mouse_x;
			}
			if (out_y)
			{
				*out_y = m_mouse_y;
			}
			return physical & ~m_suppressed_buttons;
		}

	private:
		std::array<keyboard_event, scancode_count> m_keys{};
		std::bitset<scancode_count> m_down;
		std::bitset<scancode_count> m_suppressed;
		uint32_t m_suppressed_buttons{};
		int m_mouse_x{};
		int m_mouse_y{};
	};

	// Only the verified App::Update imports use these functions, on the update thread.
	input_filter filter;

	int poll_game_event(void* event)
	{
		if (!event)
		{
			return original_poll(event);
		}
		if (h2m::macos::overlay_input_capture().keyboard && filter.release_key(event))
		{
			return 1;
		}
		int result;
		while ((result = original_poll(event)) == 1)
		{
			// SDL pumps Cocoa events, so capture can change during original_poll.
			if (filter.accepts(event, h2m::macos::overlay_input_capture()))
			{
				break;
			}
		}
		return result;
	}

	uint32_t game_mouse_state(int* x, int* y)
	{
		int actual_x{}, actual_y{};
		const auto physical = original_mouse(&actual_x, &actual_y);
		return filter.mouse(physical, actual_x, actual_y, x, y, h2m::macos::overlay_input_capture().mouse);
	}
}

bool h2m::macos::install_overlay_input(const memory::module& game)
{
	memory::module sdl("SDL2");
	original_poll = sdl.get_export("SDL_PollEvent").as<poll_fn>();
	original_mouse = sdl.get_export("SDL_GetMouseState").as<mouse_fn>();
	if (!original_poll || !original_mouse)
	{
		return false;
	}

	// The caller already verified the game UUID. These are its SDL lazy import slots
	// (otool -Iv). Call the framework exports directly so dyld cannot rebind the slots.
	auto* poll_import = reinterpret_cast<poll_fn*>(0x1004988c0 + game.slide());
	auto* mouse_import = reinterpret_cast<mouse_fn*>(0x100498840 + game.slide());
	const auto* poll_patch = memory::byte_patch::make(poll_import, &poll_game_event).get();
	const auto* mouse_patch = memory::byte_patch::make(mouse_import, &game_mouse_state).get();
	poll_patch->apply();
	mouse_patch->apply();
	if (*poll_import == poll_game_event && *mouse_import == game_mouse_state)
	{
		return true;
	}
	mouse_patch->restore();
	poll_patch->restore();
	return false;
}

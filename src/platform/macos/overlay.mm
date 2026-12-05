#include "overlay.hpp"
#include "overlay_input.hpp"
#include "game_bindings.hpp"

#include <array>
#include <thread>

#include "gui/gui.hpp"

#include <file_manager/file_manager.hpp>
#include <fonts/fonts.hpp>
#include <hooks/hooking.hpp>
#include <lua/lua_manager.hpp>
#include <memory/module.hpp>

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/runtime.h>

#include <backends/imgui_impl_metal.h>

#include <atomic>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>

void ImGui_ImplMetal_RenderSnapshot(void* backend, const ImDrawData* data, ImVec2 scale, MTLRenderPassDescriptor* pass,
    id<MTLCommandBuffer> command, id<MTLRenderCommandEncoder> encoder);

@interface H2MTextInput : NSObject<NSTextInputClient>
@property(nonatomic, weak) NSView* view;
@property(nonatomic, copy) NSAttributedString* marked;
@property(nonatomic) NSRange selection;
@property(nonatomic) NSPoint location;
@end

@implementation H2MTextInput

- (void)insertText:(id)value replacementRange:(NSRange)range
{
	(void)range;
	NSString* text = [value isKindOfClass:NSAttributedString.class] ? [value string] : value;
	if (text.UTF8String)
	{
		ImGui::GetIO().AddInputCharactersUTF8(text.UTF8String);
	}
	[self unmarkText];
}

- (void)setMarkedText:(id)value selectedRange:(NSRange)selection replacementRange:(NSRange)range
{
	(void)range;
	self.marked = [value isKindOfClass:NSAttributedString.class] ? value : [[NSAttributedString alloc] initWithString:value];
	self.selection = selection;
}

- (void)unmarkText
{
	self.marked = nil;
	self.selection = NSMakeRange(NSNotFound, 0);
}

- (BOOL)hasMarkedText { return self.marked.length != 0; }
- (NSRange)markedRange { return self.hasMarkedText ? NSMakeRange(0, self.marked.length) : NSMakeRange(NSNotFound, 0); }
- (NSRange)selectedRange { return self.hasMarkedText ? self.selection : NSMakeRange(NSNotFound, 0); }
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText { return @[]; }
- (NSUInteger)characterIndexForPoint:(NSPoint)point { (void)point; return NSNotFound; }
- (void)doCommandBySelector:(SEL)selector { (void)selector; }

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual
{
	if (!self.hasMarkedText || range.location > self.marked.length || range.length > self.marked.length - range.location)
	{
		if (actual)
		{
			*actual = NSMakeRange(NSNotFound, 0);
		}
		return nil;
	}
	if (actual)
	{
		*actual = range;
	}
	return [self.marked attributedSubstringFromRange:range];
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual
{
	if (actual)
	{
		*actual = range;
	}
	NSView* view = self.view;
	const NSPoint position = self.location;
	const NSPoint origin = NSMakePoint(NSMinX(view.bounds) + position.x,
	    view.flipped ? NSMinY(view.bounds) + position.y : NSMaxY(view.bounds) - position.y);
	return [view.window convertRectToScreen:[view convertRect:NSMakeRect(origin.x, origin.y, 1, 1) toView:nil]];
}
@end

namespace
{
	using clock_type = std::chrono::steady_clock;
	using update_fn = void (*)(void*, float);
	using pre_script_load_fn = bool (*)();
	using worker_task_fn = void (*)(void*, unsigned long);
	using send_event_fn = void (*)(id, SEL, NSEvent*);
	using cursor_fn = void (*)(void*);
	using warp_fn = void (*)(int, int);
	using present_fn = void (*)(id<MTLCommandBuffer>, SEL, id<MTLDrawable>);

	void* update_target;
	void* pre_script_load_target;
	void* worker_task_target;
	void* load_scheduler;
	void* small_scheduler;
	send_event_fn send_event_original;
	void* cursor_target;
	void* warp_target;
	bool* game_cursor_hidden;
	void* present_return_address;
	std::atomic<present_fn> original_present;
	std::atomic_bool cursor_owned;
	std::atomic_bool hooks_ready;
	std::atomic_bool input_ready;

	std::recursive_mutex worker_admission;
	std::atomic_uint active_loads;

	struct load_task_scope
	{
		load_task_scope()
		{
			const std::scoped_lock lock(worker_admission);
			++active_loads;
		}

		~load_task_scope() { --active_loads; }
	};

	struct frame_snapshot
	{
		explicit frame_snapshot(const ImDrawData& source)
		{
			data.Valid = source.Valid;
			data.DisplayPos = source.DisplayPos;
			data.DisplaySize = source.DisplaySize;
			data.CmdListsCount = source.CmdListsCount;
			data.TotalVtxCount = source.TotalVtxCount;
			data.TotalIdxCount = source.TotalIdxCount;
			data.CmdLists.reserve(source.CmdListsCount);
			textures = [NSMutableArray array];
			for (const ImDrawList* list : source.CmdLists)
			{
				auto* copy = list->CloneOutput();
				for (auto& command : copy->CmdBuffer)
				{
					// Arbitrary callbacks can reference Lua or transient main-thread data.
					if (command.UserCallback && command.UserCallback != ImDrawCallback_ResetRenderState)
					{
						command.ElemCount = 0;
						command.UserCallback = nullptr;
						command.UserCallbackData = nullptr;
					}
					else if (command.GetTexID())
					{
						[textures addObject:(__bridge id<MTLTexture>)command.GetTexID()];
					}
				}
				data.CmdLists.push_back(copy);
			}
		}

		frame_snapshot(const frame_snapshot&) = delete;
		frame_snapshot& operator=(const frame_snapshot&) = delete;

		~frame_snapshot()
		{
			for (auto* list : data.CmdLists)
			{
				IM_DELETE(list);
			}
		}

		ImDrawData data;
		__strong NSMutableArray<id<MTLTexture>>* textures;
	};

	struct presentation_state
	{
		std::mutex mutex;
		std::mutex encode_mutex;
		std::shared_ptr<const frame_snapshot> frame;
		__strong CAMetalLayer* layer;
		__strong id<MTLDevice> device;
		__weak id<MTLCommandBuffer> last_command;
		__weak id<MTLDrawable> last_drawable;
		void* backend{};
		bool seen{};
		std::atomic_bool failed{};
	};

	presentation_state& presentation()
	{
		static auto* state = new presentation_state{};
		return *state;
	}

	void publish_frame(std::shared_ptr<const frame_snapshot> frame = {})
	{
		auto& render = presentation();
		const std::scoped_lock lock(render.mutex);
		render.frame.swap(frame);
	}

	// The ImGui context and Cocoa input belong to the main thread.
	struct overlay_state
	{
		__weak NSView* view;
		__strong id<MTLDevice> device;
		__strong H2MTextInput* text;
		__strong NSTextInputContext* text_context;
		__strong NSCursor* game_cursor;
		ImGuiContext* imgui{};
		std::string ini_path;
		std::string clipboard;
		std::bitset<128> swallowed_keys;
		std::bitset<ImGuiMouseButton_COUNT> swallowed_buttons;
		int toggle_key_down{-1};
		bool cursor_was_hidden{};
		bool text_active{};
		bool present_seen{};
		bool lost_focus{};
		bool warned_no_present{};
		bool warned_no_view{};
		clock_type::time_point installed_at{};
		clock_type::time_point last_frame{};
	};

	overlay_state& overlay()
	{
		// The game unloads its Lua state independently of the graphics device.
		static auto* state = new overlay_state{};
		return *state;
	}

	NSView* find_view(NSView* view, Class game_view)
	{
		if ([view isKindOfClass:game_view] && [view.layer isKindOfClass:CAMetalLayer.class])
		{
			return view;
		}
		for (NSView* child in view.subviews)
		{
			if (NSView* found = find_view(child, game_view))
			{
				return found;
			}
		}
		return nil;
	}

	void update_cursor(overlay_state& state, bool own_cursor)
	{
		const bool already_owned = cursor_owned.exchange(own_cursor);
		if (own_cursor == already_owned)
		{
			return;
		}
		if (own_cursor)
		{
			state.game_cursor = NSCursor.currentCursor;
			state.cursor_was_hidden = *game_cursor_hidden;
			if (state.cursor_was_hidden)
			{
				[NSCursor unhide];
				*game_cursor_hidden = false;
			}
			[NSCursor.arrowCursor set];
		}
		else
		{
			if (state.cursor_was_hidden && !*game_cursor_hidden)
			{
				[NSCursor hide];
				*game_cursor_hidden = true;
			}
			[state.game_cursor set];
			state.game_cursor = nil;
		}
	}

	void set_text_active(overlay_state& state, bool active)
	{
		if (state.text_active == active)
		{
			return;
		}
		state.text_active = active;
		if (active)
		{
			[state.text_context activate];
		}
		else
		{
			[state.text_context discardMarkedText];
			[state.text_context deactivate];
		}
	}

	ImGuiKey key_for_code(unsigned code)
	{
		// macOS virtual key positions are independent of the selected keyboard layout.
		static constexpr auto keys = []
		{
			std::array<ImGuiKey, 128> map{};
			map[kVK_ANSI_A] = ImGuiKey_A;
			map[kVK_ANSI_B] = ImGuiKey_B;
			map[kVK_ANSI_C] = ImGuiKey_C;
			map[kVK_ANSI_D] = ImGuiKey_D;
			map[kVK_ANSI_E] = ImGuiKey_E;
			map[kVK_ANSI_F] = ImGuiKey_F;
			map[kVK_ANSI_G] = ImGuiKey_G;
			map[kVK_ANSI_H] = ImGuiKey_H;
			map[kVK_ANSI_I] = ImGuiKey_I;
			map[kVK_ANSI_J] = ImGuiKey_J;
			map[kVK_ANSI_K] = ImGuiKey_K;
			map[kVK_ANSI_L] = ImGuiKey_L;
			map[kVK_ANSI_M] = ImGuiKey_M;
			map[kVK_ANSI_N] = ImGuiKey_N;
			map[kVK_ANSI_O] = ImGuiKey_O;
			map[kVK_ANSI_P] = ImGuiKey_P;
			map[kVK_ANSI_Q] = ImGuiKey_Q;
			map[kVK_ANSI_R] = ImGuiKey_R;
			map[kVK_ANSI_S] = ImGuiKey_S;
			map[kVK_ANSI_T] = ImGuiKey_T;
			map[kVK_ANSI_U] = ImGuiKey_U;
			map[kVK_ANSI_V] = ImGuiKey_V;
			map[kVK_ANSI_W] = ImGuiKey_W;
			map[kVK_ANSI_X] = ImGuiKey_X;
			map[kVK_ANSI_Y] = ImGuiKey_Y;
			map[kVK_ANSI_Z] = ImGuiKey_Z;
			map[kVK_ANSI_0] = ImGuiKey_0;
			map[kVK_ANSI_1] = ImGuiKey_1;
			map[kVK_ANSI_2] = ImGuiKey_2;
			map[kVK_ANSI_3] = ImGuiKey_3;
			map[kVK_ANSI_4] = ImGuiKey_4;
			map[kVK_ANSI_5] = ImGuiKey_5;
			map[kVK_ANSI_6] = ImGuiKey_6;
			map[kVK_ANSI_7] = ImGuiKey_7;
			map[kVK_ANSI_8] = ImGuiKey_8;
			map[kVK_ANSI_9] = ImGuiKey_9;
			map[kVK_Tab] = ImGuiKey_Tab;
			map[kVK_Return] = ImGuiKey_Enter;
			map[kVK_ANSI_KeypadEnter] = ImGuiKey_KeypadEnter;
			map[kVK_Escape] = ImGuiKey_Escape;
			map[kVK_Delete] = ImGuiKey_Backspace;
			map[kVK_ForwardDelete] = ImGuiKey_Delete;
			map[kVK_Space] = ImGuiKey_Space;
			map[kVK_LeftArrow] = ImGuiKey_LeftArrow;
			map[kVK_RightArrow] = ImGuiKey_RightArrow;
			map[kVK_UpArrow] = ImGuiKey_UpArrow;
			map[kVK_DownArrow] = ImGuiKey_DownArrow;
			map[kVK_Home] = ImGuiKey_Home;
			map[kVK_End] = ImGuiKey_End;
			map[kVK_PageUp] = ImGuiKey_PageUp;
			map[kVK_PageDown] = ImGuiKey_PageDown;
			map[kVK_ANSI_Minus] = ImGuiKey_Minus;
			map[kVK_ANSI_Equal] = ImGuiKey_Equal;
			map[kVK_ANSI_LeftBracket] = ImGuiKey_LeftBracket;
			map[kVK_ANSI_RightBracket] = ImGuiKey_RightBracket;
			map[kVK_ANSI_Quote] = ImGuiKey_Apostrophe;
			map[kVK_ANSI_Semicolon] = ImGuiKey_Semicolon;
			map[kVK_ANSI_Backslash] = ImGuiKey_Backslash;
			map[kVK_ANSI_Comma] = ImGuiKey_Comma;
			map[kVK_ANSI_Period] = ImGuiKey_Period;
			map[kVK_ANSI_Slash] = ImGuiKey_Slash;
			map[kVK_ANSI_Grave] = ImGuiKey_GraveAccent;
			map[kVK_F1] = ImGuiKey_F1;
			map[kVK_F2] = ImGuiKey_F2;
			map[kVK_F3] = ImGuiKey_F3;
			map[kVK_F4] = ImGuiKey_F4;
			map[kVK_F5] = ImGuiKey_F5;
			map[kVK_F6] = ImGuiKey_F6;
			map[kVK_F7] = ImGuiKey_F7;
			map[kVK_F8] = ImGuiKey_F8;
			map[kVK_F9] = ImGuiKey_F9;
			map[kVK_F10] = ImGuiKey_F10;
			map[kVK_F11] = ImGuiKey_F11;
			map[kVK_F12] = ImGuiKey_F12;
			map[kVK_ANSI_Keypad0] = ImGuiKey_Keypad0;
			map[kVK_ANSI_Keypad1] = ImGuiKey_Keypad1;
			map[kVK_ANSI_Keypad2] = ImGuiKey_Keypad2;
			map[kVK_ANSI_Keypad3] = ImGuiKey_Keypad3;
			map[kVK_ANSI_Keypad4] = ImGuiKey_Keypad4;
			map[kVK_ANSI_Keypad5] = ImGuiKey_Keypad5;
			map[kVK_ANSI_Keypad6] = ImGuiKey_Keypad6;
			map[kVK_ANSI_Keypad7] = ImGuiKey_Keypad7;
			map[kVK_ANSI_Keypad8] = ImGuiKey_Keypad8;
			map[kVK_ANSI_Keypad9] = ImGuiKey_Keypad9;
			map[kVK_ANSI_KeypadDecimal] = ImGuiKey_KeypadDecimal;
			map[kVK_ANSI_KeypadDivide] = ImGuiKey_KeypadDivide;
			map[kVK_ANSI_KeypadMultiply] = ImGuiKey_KeypadMultiply;
			map[kVK_ANSI_KeypadMinus] = ImGuiKey_KeypadSubtract;
			map[kVK_ANSI_KeypadPlus] = ImGuiKey_KeypadAdd;
			map[kVK_ANSI_KeypadEquals] = ImGuiKey_KeypadEqual;
			return map;
		}();
		return code < keys.size() ? keys[code] : ImGuiKey_None;
	}

	void update_modifiers(ImGuiIO& io, NSEventModifierFlags flags)
	{
		io.AddKeyEvent(ImGuiMod_Shift, (flags & NSEventModifierFlagShift) != 0);
		io.AddKeyEvent(ImGuiMod_Ctrl, (flags & NSEventModifierFlagControl) != 0);
		io.AddKeyEvent(ImGuiMod_Alt, (flags & NSEventModifierFlagOption) != 0);
		io.AddKeyEvent(ImGuiMod_Super, (flags & NSEventModifierFlagCommand) != 0);
	}

	void sync_focus(overlay_state& state, bool focused)
	{
		if (state.lost_focus != focused)
		{
			return;
		}
		state.lost_focus = !focused;
		ImGui::GetIO().AddFocusEvent(focused);
		if (!focused)
		{
			state.toggle_key_down = -1;
			state.swallowed_keys.reset();
			state.swallowed_buttons.reset();
		}
	}

	void handle_text_key(overlay_state& state, NSEvent* event)
	{
		set_text_active(state, true);
		// The input context can commit text through insertText: even when it returns NO.
		[state.text_context handleEvent:event];
	}

	bool capture_event(NSEvent* event)
	{
		auto& state = overlay();
		NSView* view = state.view;
		if (!input_ready || presentation().failed)
		{
			return false;
		}
		const bool focused = view.window.isKeyWindow;
		sync_focus(state, focused);
		if (!focused || (event.window && event.window != view.window))
		{
			return false;
		}

		auto& io = ImGui::GetIO();
		const auto type = event.type;
		const bool key_event = type == NSEventTypeKeyDown || type == NSEventTypeKeyUp;
		const bool key_down = type == NSEventTypeKeyDown;
		if (key_event)
		{
			const auto code = event.keyCode;
			if (state.toggle_key_down == code || code == big::gui::toggle_key_code())
			{
				if (key_down)
				{
					state.toggle_key_down = code;
				}
				else if (state.toggle_key_down == code)
				{
					state.toggle_key_down = -1;
					big::gui::toggle(!big::g_gui->is_open());
					io.ClearEventsQueue();
					io.ClearInputKeys();
					io.AddFocusEvent(true);
					set_text_active(state, false);
					update_cursor(state, big::g_gui->is_open());
				}
				return true;
			}
		}

		const bool menu_open = big::g_gui->is_open();
		if (key_event || type == NSEventTypeFlagsChanged)
		{
			const bool capture = menu_open || io.WantCaptureKeyboard;
			update_modifiers(io, event.modifierFlags);
			if (!key_event)
			{
				return capture;
			}

			const unsigned code = event.keyCode;
			const bool paired = code < state.swallowed_keys.size() && state.swallowed_keys.test(code);
			if (code < state.swallowed_keys.size())
			{
				state.swallowed_keys.set(code, key_down && capture);
			}
			if (capture)
			{
				const auto key = key_for_code(code);
				if (ImGui::IsNamedKey(key) && !event.isARepeat)
				{
					io.AddKeyEvent(key, key_down);
				}
				if (key_down && io.WantTextInput && !(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)))
				{
					handle_text_key(state, event);
				}
			}
			return capture || paired;
		}

		switch (type)
		{
		case NSEventTypeLeftMouseDown: case NSEventTypeRightMouseDown: case NSEventTypeOtherMouseDown:
		case NSEventTypeLeftMouseUp: case NSEventTypeRightMouseUp: case NSEventTypeOtherMouseUp:
		case NSEventTypeMouseMoved: case NSEventTypeLeftMouseDragged: case NSEventTypeRightMouseDragged:
		case NSEventTypeOtherMouseDragged: case NSEventTypeScrollWheel:
			break;
		default:
			return false;
		}

		const NSPoint window_point = event.window ? event.locationInWindow : [view.window convertPointFromScreen:event.locationInWindow];
		const NSPoint point = [view convertPoint:window_point fromView:nil];
		const NSRect bounds = view.bounds;
		const bool inside = NSPointInRect(point, bounds);
		io.AddMousePosEvent(static_cast<float>(point.x - NSMinX(bounds)),
		    static_cast<float>(view.flipped ? point.y - NSMinY(bounds) : NSMaxY(bounds) - point.y));

		const bool capture = inside && (menu_open || io.WantCaptureMouse);
		if (type == NSEventTypeScrollWheel)
		{
			if (capture && event.phase != NSEventPhaseCancelled)
			{
				const float scale = event.hasPreciseScrollingDeltas ? 0.01f : 0.1f;
				io.AddMouseWheelEvent(static_cast<float>(event.scrollingDeltaX) * scale,
				    static_cast<float>(event.scrollingDeltaY) * scale);
			}
			return capture;
		}

		const bool down = type == NSEventTypeLeftMouseDown || type == NSEventTypeRightMouseDown || type == NSEventTypeOtherMouseDown;
		const bool up = type == NSEventTypeLeftMouseUp || type == NSEventTypeRightMouseUp || type == NSEventTypeOtherMouseUp;
		if (type == NSEventTypeMouseMoved)
		{
			return capture;
		}
		const bool left = type == NSEventTypeLeftMouseDown || type == NSEventTypeLeftMouseUp || type == NSEventTypeLeftMouseDragged;
		const bool right = type == NSEventTypeRightMouseDown || type == NSEventTypeRightMouseUp || type == NSEventTypeRightMouseDragged;
		const auto button = left ? size_t{0} : right ? size_t{1} : static_cast<size_t>(event.buttonNumber);
		const bool paired = !down && button < state.swallowed_buttons.size() && state.swallowed_buttons.test(button);
		if ((down || up) && button < state.swallowed_buttons.size() && (capture || paired))
		{
			state.swallowed_buttons.set(button, down);
			io.AddMouseButtonEvent(static_cast<int>(button), down);
		}
		return capture || paired;
	}

	bool should_consume_event(NSEvent* event)
	{
		if (!hooks_ready || ![NSThread isMainThread])
		{
			return false;
		}
		return capture_event(event);
	}

	void send_event(id app, SEL selector, NSEvent* event)
	{
		if (!should_consume_event(event))
		{
			send_event_original(app, selector, event);
		}
	}

	void make_cursor_current(void* cursor)
	{
		if (!cursor_owned.load())
		{
			big::hooking::detour_hook_helper::get_original<cursor_fn>(cursor_target)(cursor);
		}
	}

	// The optimized game function omits its unused WindowsDesc argument.
	void warp_cursor(int x, int y)
	{
		if (!cursor_owned.load())
		{
			big::hooking::detour_hook_helper::get_original<warp_fn>(warp_target)(x, y);
		}
	}

	void render_present(id<MTLCommandBuffer> command, id<MTLDrawable> drawable)
	{
		if (![drawable conformsToProtocol:@protocol(CAMetalDrawable)] || command.status > MTLCommandBufferStatusEnqueued)
		{
			return;
		}
		auto& render = presentation();
		id<CAMetalDrawable> target = (id<CAMetalDrawable>)drawable;
		id<MTLTexture> texture = target.texture;
		if (!texture || !texture.width || !texture.height)
		{
			return;
		}

		std::shared_ptr<const frame_snapshot> frame;
		void* backend;
		{
			const std::scoped_lock lock(render.mutex);
			if (render.failed || target.layer != render.layer || command.device != render.device ||
			    (render.last_command == command && render.last_drawable == drawable))
			{
				return;
			}
			render.last_command = command;
			render.last_drawable = drawable;
			if (!render.seen)
			{
				render.seen = true;
				LOG(INFO) << "Metal overlay verified the game drawable (present on "
				          << ([NSThread isMainThread] ? "main thread)" : "render thread)");
			}
			frame = render.frame;
			backend = render.backend;
		}
		if (!frame || !frame->data.CmdListsCount || frame->data.DisplaySize.x <= 0 || frame->data.DisplaySize.y <= 0)
		{
			return;
		}

		const ImVec2 scale(static_cast<float>(texture.width) / frame->data.DisplaySize.x,
		    static_cast<float>(texture.height) / frame->data.DisplaySize.y);
		auto* pass = [MTLRenderPassDescriptor renderPassDescriptor];
		pass.colorAttachments[0].texture = texture;
		pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
		pass.colorAttachments[0].storeAction = MTLStoreActionStore;

		const std::scoped_lock encode(render.encode_mutex);
		id<MTLRenderCommandEncoder> encoder = [command renderCommandEncoderWithDescriptor:pass];
		if (!encoder)
		{
			render.failed = true;
			LOG(ERROR) << "Metal overlay disabled: no render command encoder";
			return;
		}
		ImGui_ImplMetal_RenderSnapshot(backend, &frame->data, scale, pass, command, encoder);
		[encoder endEncoding];
		// The game can use unretained command buffers.
		[command addCompletedHandler:^(id<MTLCommandBuffer>) { (void)frame; }];
	}

	void present_drawable(id<MTLCommandBuffer> command, SEL selector, id<MTLDrawable> drawable)
	{
		if (__builtin_extract_return_addr(__builtin_return_address(0)) == present_return_address)
		{
			@autoreleasepool
			{
				render_present(command, drawable);
			}
		}
		original_present.load()(command, selector, drawable);
	}

	void init_fonts(ImGuiIO& io)
	{
		for (const float size : {20.f, 28.f, 24.f, 18.f})
		{
			ImFontConfig primary{};
			primary.FontDataOwnedByAtlas = false;
			io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(font_storopia), sizeof(font_storopia), size, &primary);
			ImFontConfig merge{};
			merge.MergeMode = true;
			io.Fonts->AddFontFromFileTTF("/System/Library/Fonts/Helvetica.ttc", size, &merge, io.Fonts->GetGlyphRangesCyrillic());
			io.Fonts->AddFontFromFileTTF("/System/Library/Fonts/Hiragino Sans GB.ttc", size, &merge, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
		}
		ImFontConfig icons{};
		icons.FontDataOwnedByAtlas = false;
		io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(font_icons), sizeof(font_icons), 24.f, &icons);
	}

	bool prepare_metal(overlay_state& state, CAMetalLayer* layer)
	{
		id<MTLDevice> device = layer.device;
		id<MTLCommandQueue> probe_queue = [device newCommandQueue];
		id<MTLCommandBuffer> probe = [probe_queue commandBuffer];
		const SEL selector = @selector(presentDrawable:);
		Class command_class = object_getClass(probe);
		Method method = command_class ? class_getInstanceMethod(command_class, selector) : nullptr;
		if (!method)
		{
			return false;
		}

		IMGUI_CHECKVERSION();
		state.imgui = ImGui::CreateContext();
		auto& io = ImGui::GetIO();
		state.ini_path = big::g_file_manager.get_project_file("imgui.ini").get_path().string();
		io.IniFilename = state.ini_path.c_str();
		io.ConfigMacOSXBehaviors = true;
		io.GetClipboardTextFn = [](void* user)
		{
			auto& clipboard = static_cast<overlay_state*>(user)->clipboard;
			NSString* contents = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
			clipboard = contents.UTF8String ?: "";
			return clipboard.c_str();
		};
		io.SetClipboardTextFn = [](void*, const char* text)
		{
			[NSPasteboard.generalPasteboard clearContents];
			[NSPasteboard.generalPasteboard setString:[NSString stringWithUTF8String:text] forType:NSPasteboardTypeString];
		};
		io.ClipboardUserData = &state;
		io.SetPlatformImeDataFn = [](ImGuiViewport*, ImGuiPlatformImeData* data)
		{
			overlay().text.location = NSMakePoint(data->InputPos.x, data->InputPos.y + data->InputLineHeight);
		};
		init_fonts(io);
		if (!ImGui_ImplMetal_Init(device) || !ImGui_ImplMetal_CreateDeviceObjects(device) || !io.Fonts->TexID)
		{
			if (io.BackendRendererUserData)
			{
				ImGui_ImplMetal_Shutdown();
			}
			ImGui::DestroyContext(state.imgui);
			state.imgui = nullptr;
			return false;
		}

		state.text = [H2MTextInput new];
		state.text_context = [[NSTextInputContext alloc] initWithClient:state.text];
		state.device = device;
		state.installed_at = clock_type::now();
		{
			auto& render = presentation();
			const std::scoped_lock lock(render.mutex);
			render.backend = io.BackendRendererUserData;
			render.device = device;
		}

		big::gui::init_pref();
		auto* gui = new big::gui();
		gui->dx_init();

		original_present.store(reinterpret_cast<present_fn>(method_getImplementation(method)));
		const auto replacement = reinterpret_cast<IMP>(present_drawable);
		if (!class_addMethod(command_class, selector, replacement, method_getTypeEncoding(method)))
		{
			method_setImplementation(method, replacement);
		}
		return true;
	}

	void update_overlay(float delta)
	{
		const std::unique_lock admission(worker_admission, std::try_to_lock);
		if (!admission || active_loads)
		{
			return;
		}
		const std::unique_lock lock(h2m::macos::lua_mutex(), std::try_to_lock);
		if (!lock)
		{
			return;
		}
		auto& state = overlay();
		auto& render = presentation();
		if (render.failed)
		{
			input_ready = false;
			update_cursor(state, false);
			set_text_active(state, false);
			return;
		}
		const Class game_view = NSClassFromString(@"ForgeMTLView");
		NSView* view = state.view;
		if (!view.window.isVisible && game_view)
		{
			view = nil;
			for (NSWindow* window in NSApp.windows)
			{
				NSView* candidate = find_view(window.contentView, game_view);
				if (candidate && window.isVisible)
				{
					view = candidate;
					break;
				}
				view = view ?: candidate;
			}
		}
		CAMetalLayer* layer = static_cast<CAMetalLayer*>(view.layer);
		if (!layer || !big::g_lua_manager)
		{
			input_ready = false;
			if (!layer && big::g_lua_manager && !state.warned_no_view)
			{
				state.warned_no_view = true;
				LOG(WARNING) << "Metal overlay waiting for the Forge view";
			}
			if (state.imgui)
			{
				sync_focus(state, false);
			}
			state.view = nil;
			publish_frame();
			update_cursor(state, false);
			set_text_active(state, false);
			return;
		}

		if (!state.imgui && !prepare_metal(state, layer))
		{
			render.failed = true;
			LOG(ERROR) << "Metal overlay disabled: backend or present hook setup failed";
			return;
		}
		if (layer.device != state.device)
		{
			input_ready = false;
			render.failed = true;
			publish_frame();
			update_cursor(state, false);
			set_text_active(state, false);
			LOG(ERROR) << "Metal overlay disabled: the game changed Metal devices";
			return;
		}
		std::shared_ptr<const frame_snapshot> retired;
		{
			const std::scoped_lock lock(render.mutex);
			if (render.layer != layer)
			{
				render.layer = layer;
				render.seen = false;
				retired.swap(render.frame);
			}
			state.present_seen = render.seen;
		}
		state.view = view;
		state.text.view = view;
		input_ready = state.present_seen;
		if (!state.present_seen)
		{
			if (!state.warned_no_present && clock_type::now() - state.installed_at > std::chrono::seconds(10))
			{
				state.warned_no_present = true;
				LOG(WARNING) << "Metal overlay waiting for the verified presentation call";
			}
			update_cursor(state, false);
			return;
		}

		const NSSize points = view.bounds.size;
		if (points.width <= 0 || points.height <= 0)
		{
			publish_frame();
			update_cursor(state, false);
			return;
		}

		auto& io = ImGui::GetIO();
		const bool focused = view.window.isKeyWindow;
		sync_focus(state, focused);
		set_text_active(state, focused && io.WantTextInput);
		update_cursor(state, focused && big::g_gui->is_open());
		io.DisplaySize = ImVec2(static_cast<float>(points.width), static_cast<float>(points.height));
		const NSSize pixels = layer.drawableSize;
		io.DisplayFramebufferScale = ImVec2(static_cast<float>(pixels.width / points.width),
		    static_cast<float>(pixels.height / points.height));
		const auto now = clock_type::now();
		io.DeltaTime = state.last_frame == clock_type::time_point{} ? delta : std::chrono::duration<float>(now - state.last_frame).count();
		if (!std::isfinite(io.DeltaTime) || io.DeltaTime <= 0.f)
		{
			io.DeltaTime = 1.f / 60.f;
		}
		state.last_frame = now;

		ImGui::NewFrame();
		big::g_gui->dx_on_tick();
		ImGui::Render();
		publish_frame(std::shared_ptr<const frame_snapshot>(new frame_snapshot(*ImGui::GetDrawData()), [](const frame_snapshot* frame)
		{
			// ImGui's allocator updates debug metrics in the current context.
			if ([NSThread isMainThread])
			{
				delete frame;
			}
			else
			{
				dispatch_async(dispatch_get_main_queue(), ^{ delete frame; });
			}
		}));
	}

	bool pre_script_load()
	{
		// This also runs inline, outside the scheduler, if queuing a load fails.
		const load_task_scope busy;
		const std::scoped_lock lock(h2m::macos::lua_mutex());
		return big::hooking::detour_hook_helper::get_original<pre_script_load_fn>(pre_script_load_target)();
	}

	void execute_worker_task(void* scheduler, unsigned long task)
	{
		const auto original = big::hooking::detour_hook_helper::get_original<worker_task_fn>(worker_task_target);
		if (scheduler != load_scheduler && scheduler != small_scheduler)
		{
			original(scheduler, task);
			return;
		}
		// Load tasks can wait for other tasks or for the main thread. Admission
		// excludes overlay Lua without holding any mutex while the native task runs.
		const load_task_scope busy;
		original(scheduler, task);
	}

	void iris_update(void* app, float delta)
	{
		big::hooking::detour_hook_helper::get_original<update_fn>(update_target)(app, delta);
		if (!hooks_ready)
		{
			return;
		}
		if (![NSThread isMainThread])
		{
			if (hooks_ready.exchange(false))
			{
				input_ready = false;
				LOG(ERROR) << "Metal overlay disabled: IrisApp::Update ran off the main thread";
				dispatch_async(dispatch_get_main_queue(), ^{
					auto& state = overlay();
					presentation().failed = true;
					publish_frame();
					update_cursor(state, false);
					set_text_active(state, false);
				});
			}
			return;
		}
		@autoreleasepool
		{
			update_overlay(delta);
		}
	}

	template<typename Fn>
	bool install(const char* name, void* address, Fn function)
	{
		big::hooking::detour_hook_helper::add(name, address, reinterpret_cast<void*>(function));
		return big::hooking::detour_hook_helper::is_enabled(address);
	}

	// -[ForgeApplication sendEvent:] never runs: at runtime NSApp is a plain
	// NSApplication (behind a KVO subclass), not ForgeApplication or the Info.plist
	// principal class. Swap the NSApplication method itself so any subclass that
	// inherits or calls super reaches us, without patching AppKit's code.
	bool install_send_event()
	{
		Method method = class_getInstanceMethod([NSApplication class], @selector(sendEvent:));
		if (!method)
		{
			return false;
		}
		send_event_original = reinterpret_cast<send_event_fn>(method_setImplementation(method, reinterpret_cast<IMP>(send_event)));
		LOG(INFO) << "Overlay Cocoa events hooked on NSApplication";
		return send_event_original != nullptr;
	}

	void* verified_present_return(const memory::module& game)
	{
		const auto invoker = game.get_symbol("_ZN5eastl8internal20function_base_detailILi16EE16function_managerIZN3sgg7IrisApp4InitEvE3$_0vJEE7InvokerERKNS0_15functor_storageILi16EEE").as<std::uintptr_t>();
		const auto stub = game.get_symbol("_objc_msgSend$presentDrawable:").as<std::uintptr_t>();
		// UUID-gated IrisApp render invoker, 0x1000bf25c: bl objc_msgSend$presentDrawable:.
		const auto call = invoker + 0xa6c;
		if (!invoker || !stub || !game.contains(memory::handle(call + sizeof(uint32_t))))
		{
			return nullptr;
		}
		const auto displacement = static_cast<int64_t>(stub) - static_cast<int64_t>(call);
		if (displacement % 4 || displacement < -(1 << 27) || displacement >= (1 << 27))
		{
			return nullptr;
		}
		uint32_t instruction{};
		std::memcpy(&instruction, reinterpret_cast<const void*>(call), sizeof(instruction));
		const auto expected = 0x94000000u | (static_cast<uint32_t>(displacement / 4) & 0x03ffffffu);
		return instruction == expected ? reinterpret_cast<void*>(call + sizeof(instruction)) : nullptr;
	}
}

namespace h2m::macos
{
	game_input_capture overlay_input_capture()
	{
		if (!input_ready || !hooks_ready || ![NSThread isMainThread] || presentation().failed || !overlay().view.window.isKeyWindow)
		{
			return {};
		}
		const auto& io = ImGui::GetIO();
		const bool menu_open = big::g_gui->is_open();
		return {menu_open || io.WantCaptureKeyboard, menu_open || io.WantCaptureMouse};
	}

	void reset_overlay_frame()
	{
		const std::scoped_lock lock(lua_mutex());
		input_ready = false;
		publish_frame();
	}

	void install_overlay(const memory::module& game)
	{
		update_target = game.get_symbol("_ZN3sgg7IrisApp6UpdateEf").as<void*>();
		pre_script_load_target = game.get_symbol("_ZN3sgg15ProgressManager13PreScriptLoadEv").as<void*>();
		worker_task_target = game.get_symbol("_ZL14memberTaskFuncIN3sgg13WorkerManagerEXadL_ZNS1_10ExecuteCmdEmEEEvPvm").as<void*>();
		load_scheduler = game.get_symbol("_ZN3sgg15PlatformService17LoadTaskSchedulerE").as<void*>();
		small_scheduler = game.get_symbol("_ZN3sgg15PlatformService18SmallTaskSchedulerE").as<void*>();
		cursor_target = game.get_symbol("_ZN3sgg11macOSCursor11MakeCurrentEv").as<void*>();
		warp_target = game.get_symbol("_Z24setMousePositionRelativePK11WindowsDescii").as<void*>();
		game_cursor_hidden = game.get_symbol("gCursorVisible").as<bool*>();
		present_return_address = verified_present_return(game);
		if (!update_target || !pre_script_load_target || !worker_task_target || !load_scheduler || !small_scheduler ||
		    !cursor_target || !warp_target || !game_cursor_hidden || !present_return_address)
		{
			LOG(WARNING) << "Metal overlay disabled: required game symbols or presentation call unavailable";
			return;
		}
		hooks_ready = install_send_event() &&
		              install_overlay_input(game) &&
		              install("Overlay cursor selection", cursor_target, make_cursor_current) &&
		              install("Overlay cursor positioning", warp_target, warp_cursor) &&
		              install("Overlay Lua load serialization", pre_script_load_target, pre_script_load) &&
		              install("Overlay load task admission", worker_task_target, execute_worker_task) &&
		              install("Overlay update", update_target, iris_update);
		if (!hooks_ready)
		{
			LOG(ERROR) << "Metal overlay disabled: a game detour failed";
		}
	}
}

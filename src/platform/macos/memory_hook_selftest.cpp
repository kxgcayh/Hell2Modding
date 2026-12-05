#include <hooks/hooking.hpp>
#include <logger/logger.hpp>
#include <memory/all.hpp>
#include <memory/gm_address.hpp>

#include <cstdlib>
#include <string_view>

namespace
{
	using fn = int (*)(int);
	using method = int (*)(void*, int);

	int local_detour(int value)
	{
		return big::hooking::get_original<local_detour>()(value) + 100;
	}

	int exported_detour(int value)
	{
		return big::hooking::get_original<exported_detour>()(value) + 200;
	}

	int virtual_detour(void*, int value)
	{
		return value + 300;
	}

	void require(bool condition, const char* message)
	{
		if (!condition)
		{
			throw std::runtime_error(message);
		}
	}

	void test_detours(memory::handle local_address, memory::handle exported_address)
	{
		const auto local = local_address.as<fn>();
		const auto exported = exported_address.as<fn>();
		require(local(2) == 12 && exported(2) == 6, "detour baseline");
		big::hooking hooks;
		hooks.enable();
		using queue = big::hooking::detour_hook_helper;
		queue::add_queue<local_detour>("local fixture", local_address.as<void*>());
		queue::add_queue<exported_detour>("exported fixture", exported_address.as<void*>());
		queue::execute_queue();
		require(local(2) == 112 && exported(2) == 206, "queued detours and original trampolines");
		LOG(INFO) << "Self-test detours with get_original: local 12 -> 112, export 6 -> 206";
		hooks.disable();
		require(local(2) == 12 && exported(2) == 6, "restored detours");
		hooks.enable();
		require(local(2) == 112 && exported(2) == 206, "re-enabled detours");
		hooks.disable();
		require(local(2) == 12 && exported(2) == 6, "restored re-enabled detours");
		LOG(INFO) << "Self-test detours: disabled, re-enabled, and restored both targets";

		big::detour_hook reusable("reusable fixture", exported_address.as<void*>(), reinterpret_cast<void*>(exported_detour));
		reusable.enable();
		require(exported(2) == 206, "prepared detour enabled before reset");
		reusable.set_instance("reused fixture", exported_address.as<void*>(), reinterpret_cast<void*>(exported_detour));
		reusable.enable();
		require(exported(2) == 206, "Dobby target registration released by reset");
		reusable.disable();
		require(exported(2) == 6, "reused detour restored");
		LOG(INFO) << "Self-test detour reset: same target hooked again and restored";
	}

	void test_patch(memory::module& host)
	{
		const auto address = host.get_export("h2m_test_patch");
		require(static_cast<bool>(address.as<void*>()) && host.contains(address), "__TEXT patch target");
		const auto target = address.as<int (*)()>();
		const memory::range instruction(address, sizeof(std::uint32_t));
		const memory::pattern original("60 00 ?? 52");
		require(instruction.scan(original) == address && instruction.scan_all(original).size() == 1, "__TEXT pattern scan");
		auto* bytes = address.as<std::uint32_t*>();
		require(*bytes == 0x52800060 && target() == 3, "byte patch baseline");
		auto* patch = memory::byte_patch::make(bytes, std::uint32_t{0x528000e0}).get();
		patch->apply();
		const bool applied = *bytes == 0x528000e0 && target() == 7;
		patch->remove();
		require(applied && *bytes == 0x52800060 && target() == 3, "applied and restored __TEXT patch");
		LOG(INFO) << "Self-test __TEXT byte patch: 3 -> 7 -> 3";
	}

	void test_vtables(memory::module& host)
	{
		const auto factory = host.get_export("h2m_test_object").as<void* (*)()>();
		const auto dispatch = host.get_export("h2m_test_dispatch").as<method>();
		const auto rtti = host.get_export("h2m_test_rtti").as<bool (*)(void*)>();
		require(factory && dispatch && rtti, "vtable fixture exports");
		auto* object = factory();
		require(dispatch(object, 2) == 1 && rtti(object), "vtable baseline");
		auto** table = *static_cast<void***>(object);
		const auto detour = reinterpret_cast<void*>(virtual_detour);

		big::vmt_hook vmt(object, 1);
		vmt.hook(0, detour);
		vmt.enable();
		require(dispatch(object, 2) == 302 && vmt.get_original<method>(0)(object, 2) == 1 && rtti(object), "per-object vtable hook");
		vmt.disable();
		require(dispatch(object, 2) == 1, "restored per-object vtable");

		big::vtable_hook shared(table, 1);
		shared.hook(0, detour);
		shared.enable();
		require(dispatch(object, 2) == 302 && shared.get_original<method>(0)(object, 2) == 1, "shared vtable hook");
		shared.disable();
		require(dispatch(object, 2) == 1, "restored shared vtable");
		LOG(INFO) << "Self-test vtables: per-object and shared 1 -> 302 -> 1, RTTI preserved";
	}
}

extern "C" bool h2m_run_memory_hook_selftest(std::uintptr_t local_nm, std::uintptr_t export_nm)
{
	const char* requested = std::getenv("H2M_SELFTEST");
	if (!requested || std::string_view(requested) != "1" ||
	    big::platform::main_module_path().filename() != "h2m-memory-hook-host")
	{
		return false;
	}

	try
	{
		memory::module host("");
		require(host.loaded() && host.size() > 0, "main module loaded");
		memory::module named("h2m-memory-hook-host");
		require(named.loaded() && named.begin() == host.begin(), "module basename lookup");
		const auto local = host.get_symbol("__ZL13local_fixturei");
		const auto exported = host.get_export("h2m_test_exported");
		require(local == named.get_symbol("local_fixture(int)") && local == host.get_symbol("_ZL13local_fixturei") &&
		        local.as<std::uintptr_t>() == local_nm + host.slide() && !host.get_export("_ZL13local_fixturei"), "local mangled and demangled names vs nm + slide");
		require(exported == host.get_symbol("h2m_test_exported") && exported.as<std::uintptr_t>() == export_nm + host.slide(), "exported name vs nm + slide");
		LOG(INFO) << std::format("Self-test symbols: slide {:#x}, local {:#x} ({:#x} + slide), export {:#x} ({:#x} + slide)",
		    host.slide(), local.as<std::uintptr_t>(), local_nm, exported.as<std::uintptr_t>(), export_nm);

		test_detours(local, exported);
		test_patch(host);
		test_vtables(host);
		LOG(INFO) << "Self-test passed";
		return true;
	}
	catch (const std::exception& error)
	{
		LOG(ERROR) << "Self-test failed: " << error.what();
		return false;
	}
}

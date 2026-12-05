#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <thread>
#include <typeinfo>

__attribute__((noinline)) static int local_fixture(int value)
{
	return value + 10;
}

extern "C" __attribute__((noinline)) int h2m_test_exported(int value)
{
	return value * 3;
}

extern "C" __attribute__((naked)) int h2m_test_patch()
{
	asm("mov w0, #3\nret");
}

struct fixture
{
	virtual int value(int input) { return input - 1; }
};

extern "C" void* h2m_test_object()
{
	static fixture object;
	return &object;
}

extern "C" __attribute__((noinline)) int h2m_test_dispatch(void* object, int input)
{
	return static_cast<fixture*>(object)->value(input);
}

extern "C" __attribute__((noinline)) bool h2m_test_rtti(void* object)
{
	return typeid(*static_cast<fixture*>(object)) == typeid(fixture);
}

int main(int argc, char** argv)
{
	using run_test = bool (*)(std::uintptr_t, std::uintptr_t);
	const auto selftest = reinterpret_cast<run_test>(dlsym(RTLD_DEFAULT, "h2m_run_memory_hook_selftest"));
	if (argc != 3 || !selftest || local_fixture(2) != 12)
	{
		std::fputs("Test setup failed\n", stderr);
		return 1;
	}
	std::atomic_bool stop{};
	std::atomic_bool bad_result{};
	std::atomic_uint calls{};
	std::thread peer([&]
	{
		while (!stop.load())
		{
			const auto result = h2m_test_exported(2);
			if (result != 6 && result != 206)
			{
				bad_result = true;
			}
			++calls;
		}
	});
	while (!calls.load())
	{
		std::this_thread::yield();
	}

	const bool passed = selftest(std::strtoull(argv[1], nullptr, 16), std::strtoull(argv[2], nullptr, 16));
	stop = true;
	peer.join();
	std::printf("Host result: %s (peer made %u valid calls)\n", passed && !bad_result ? "PASS" : "FAIL", calls.load());
	return passed && !bad_result ? 0 : 1;
}

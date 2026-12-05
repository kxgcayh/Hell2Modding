#include "game_bindings.hpp"

#include <hades2/pdb_symbol_map.hpp>
#include <memory/module.hpp>

namespace h2m::macos
{
	void resolve_binding_symbols()
	{
		static const auto resolved = []
		{
			const memory::module game("Hades II");
			constexpr std::pair<const char*, const char*> symbols[] = {
			    {"LZ4_decompress_safe", "LZ4_decompress_safe"},
			    {"fsAppendPathComponent", "fsAppendPathComponent"},
			    {"sgg::AudioManager::LoadBank", "_ZN3sgg12AudioManager8LoadBankEN5eastl17basic_string_viewIcEENS_12PackageGroupE"},
			    {"sgg::AudioManager::mFmodStudioSystemPtr", "_ZN3sgg12AudioManager20mFmodStudioSystemPtrE"},
			    {"sgg::HashGuid::gStringBuffer", "_ZN3sgg8HashGuid13gStringBufferE"},
			    {"sgg::HashGuid::Lookup", "_ZN3sgg8HashGuid6LookupEPKcm"},
			    {"sgg::GameDataManager::ReadGameData", "_ZN3sgg15GameDataManager12ReadGameDataEv"},
			    {"sgg::GameAssetManager::LoadPackage", "_ZN3sgg16GameAssetManager11LoadPackageENS_8HashGuidENS_12PackageGroupE"},
			};

			for (const auto& [name, symbol] : symbols)
			{
				const auto address = game.get_symbol(symbol);
				big::hades2_symbol_to_address.emplace(name, address.as<std::uintptr_t>());
				if (!address)
				{
					LOG(ERROR) << "Game binding symbol missing or ambiguous: " << name;
				}
			}
			return true;
		}();
		(void)resolved;
	}
}

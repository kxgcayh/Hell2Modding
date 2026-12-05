# Hell 2 Modding

[Hades Modding Discord](https://discord.com/invite/KuMbyrN)

---

## About

If you're enjoying this project, and want to support me, you can [buy me a coffee here](https://ko-fi.com/xiaoxiao921).

Hell 2 Modding is a modding plugin / framework for Hades II.

It's using [ReturnOfModding](https://github.com/xiaoxiao921/ReturnOfModdingBase) as a base. You can check its README for more information on how it works.

It also uses [lovely-lib](https://github.com/xiaoxiao921/lovely-lib), a library that employs the same patching system as [lovely-injector](https://github.com/ethangreen-dev/lovely-injector/), except for `module` patching, which is already handled by RoM. For more details, see the [lovely-lib documentation](https://github.com/xiaoxiao921/lovely-lib?tab=readme-ov-file#patches).

## Mod Manager Installation

- [Follow the instructions here.](https://github.com/ebkr/r2modmanPlus?tab=readme-ov-file#first-time-installing)

## Manual Installation

- Place the main Hell2Modding file, called `d3d12.dll`, next to the game executable called `Hades2.exe` in the game's `Ship` folder.

- To uninstall the mod loader or revert to a vanilla experience without mods, you can simply rename or delete the `d3d12.dll` file.

## Manual Installation (macOS, Apple Silicon, Steam)

- Place `libhell2modding.dylib` and `hell2modding-launch.sh` next to `Hades II.app`, in the game's `Hades II` folder (Steam > Hades II > Manage > Browse local files).

- In Steam, open Hades II > Properties > General > Launch Options and paste the line below, with the path to your game folder. Keep the quotes and `%command%`. This is needed once: macOS has no file the game loads on its own, so Steam has to start the game through the script.

  `"/path/to/Hades II/hell2modding-launch.sh" %command%`

- Mods go in the `ReturnOfModding` folder next to the game (`plugins` and `plugins_data`), as on Windows.

- Press F8 in-game to open the mod menu. On Mac keyboards F8 is usually a media key, so press Fn+F8.

- To uninstall the mod loader or revert to a vanilla experience without mods, you can simply rename or delete the `libhell2modding.dylib` file. The game then starts vanilla. You can also clear the Launch Options.

- After a game update the loader turns itself off until a matching build is released, and the game runs vanilla.

## Creating mods

- [Checkout the template created by the modding community](https://github.com/SGG-Modding/Hades2ModTemplate)

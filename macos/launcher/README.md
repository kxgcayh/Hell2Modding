# Install Hell2Modding on macOS

Use an Apple Silicon Mac and the Steam version of Hades II. Run these commands from the Hell2Modding checkout, with the neighboring RoM and lovely-lib checkouts in place.

```sh
cmake --preset macos-arm64-Release
cmake --build out/build/macos-arm64-Release
macos/launcher/install.sh
```

If you already built the Debug preset, run `macos/launcher/install.sh --debug` instead. The installer puts the loader and launcher in `~/Library/Application Support/Hell2Modding/`. It keeps any existing mods and settings there.

Copy the installer’s printed line to **Steam > Hades II > Properties > General > Launch Options**. Keep the quotes and `%command%`. Start the game from Steam. In-game, press **F8** to open the mod menu. Use **Fn+F8** if F8 is a media key on your keyboard.

If you want the installer to set Launch Options for you, quit Steam and add `--set-steam-launch-option` to the install command. This requires Python 3.9 or newer. It saves a backup for each Steam profile it changes. If the Steam process check is unavailable, paste the printed line by hand.

## Mods and profiles

The default mod folder is `~/Library/Application Support/Hell2Modding/ReturnOfModding/`. Put mod folders in `plugins/` and their associated data in `plugins_data/`, both under `ReturnOfModding/`. This is the same layout used by r2modman.

A launcher such as r2modmac can pass `rom_modding_root_folder "/path/to/profile"` as two game arguments. The loader then uses `ReturnOfModding/` inside that profile. A caller can also set the `rom_modding_root_folder` environment variable. The explicit game argument takes priority.

## Vanilla, updates, and uninstalling

Clear the launch option in Steam to start vanilla. For a temporary check, put `H2M_DISABLE=1 ` before the installed launcher command in Launch Options and remove it when you want mods again.

After a game update, an unsupported build starts with hooks disabled. Look for the build UUID in `ReturnOfModding/LogOutput.log`. If the wrapper cannot load the dylib, it records the reason in `launcher.log` beside the launcher and starts vanilla.

Run `macos/launcher/uninstall.sh` from the checkout. Quit Steam first if the installer set the launch option. The uninstaller restores the previous option if its own value is still present. If you pasted the option by hand, clear it in Steam. Mods and settings stay on disk by default. Add `--delete-mods` and confirm the prompt to delete them.

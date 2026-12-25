# BedrockMCP
An MCP server implementation for Minecraft (Windows), inspired by [mcpelauncher-agent](https://github.com/bedrock-mc/mcpelauncher-agent).

## Features
- `bedrock_mcp_host` (`bedrock_mcp_host.exe` on Windows, a native binary on Linux for any Wine-based launcher), a stdio MCP server that the MCP client starts by itself. Its `launch` tool starts Minecraft, injects the DLL, and waits until the in-game tools answer; `close` quits the game; `status` reports the state. Every other tool is forwarded to the DLL.
- A DLL injected into `Minecraft.Windows.exe` (GDK build) that serves MCP over HTTP at `127.0.0.1:18080/mcp`.
- Screenshot capture via Windows.Graphics.Capture, falling back to reading the Direct3D 12 back buffer at `Present` where WGC is unavailable (Wine, such as [BedrockOnLinux](https://github.com/Wyze3306/BedrockOnLinux)).
- Window-local keyboard and mouse input with a virtual pointer and an optional legacy `MouseDevice::feed` backend.
- Tools: `launch`, `close`, `status` (host only), `screenshot`, `state`, `move`, `click`, `look`, `scroll`, `key`, `hold_key` (hold a key for a duration), `type`, `chat`, `batch` (several actions in one call for precise timing, e.g. double-tap to fly or holding two keys at once), `wait`, `focus`, `open_uri`, `ping`.

## Setup
Download `bedrock_mcp.dll`, `bedrock_mcp_host.exe`, `find_feed_signature.py`, and `config.example.json` from the latest release, and keep them in the same folder. The server reads `config.json` from that folder and creates it with defaults on first run, so copying `config.example.json` to `config.json` is optional (do it to customize port, auth, keybinds, `launch_command`, or `wine_loader`).

Register the host with Claude Code:

```powershell
claude mcp add bedrock -- C:\path\to\bedrock_mcp_host.exe
```

Other MCP clients take a stdio `mcpServers` entry:

```json
{
  "mcpServers": {
    "bedrock": {
      "command": "C:\\path\\to\\bedrock_mcp_host.exe"
    }
  }
}
```

The client starts the host when a session begins. The agent calls `launch` to start the game and inject the DLL (it only injects when the game is already running), and `close` to quit. By default `launch` opens the `minecraft:` protocol; set `launch_command` in `config.json` to a full command line to start the game another way.

### Linux (Wine, GDK-Proton, WineGDK)

The Linux host works with any launcher that runs `Minecraft.Windows.exe` under Wine, such as [BedrockOnLinux](https://github.com/Wyze3306/BedrockOnLinux). Download `bedrock_mcp_host` (the Linux binary), `bedrock_mcp_injector.exe` and `bedrock_mcp.dll` into one folder, and register the host:

```bash
claude mcp add bedrock -- /path/to/bedrock_mcp_host
```

Set `launch_command` in `config.json` to the shell command that starts the game through your launcher, for example:

```json
"launch_command": "bedrock-on-linux play"
```

```json
"launch_command": "BOL_HOME=$HOME/.local/share/bedrock-on-linux/profiles/main $HOME/BedrockOnLinux-x86_64.AppImage play"
```

`launch` runs that command in the background unless the game is already running, then finds the `Minecraft.Windows.exe` process. From that process it takes `WINEPREFIX`, the other `WINE*` variables, and the Wine loader next to its executable. Once the game reaches its main menu, `launch` runs `bedrock_mcp_injector.exe` with that loader in the same prefix. No launcher-specific support is needed. `close` sends SIGTERM to the game and kills it after 15 s.

If the loader cannot be found (for example when the launcher runs Wine inside a container whose paths do not exist outside it), set `wine_loader` to the `wine` binary of the launcher's Wine or Proton build, such as `~/.local/share/bedrock-on-linux/proton/GDK-Proton-xuser/files/bin/wine`.

### Direct HTTP

The DLL's HTTP endpoint also works without the host, once the DLL is injected (for example by calling `launch` once). Register it with Claude Code:

```powershell
claude mcp add --transport http bedrock http://127.0.0.1:18080/mcp
```

Other MCP clients take an `mcpServers` entry in their config JSON:

```json
{
  "mcpServers": {
    "bedrock": {
      "type": "http",
      "url": "http://127.0.0.1:18080/mcp"
    }
  }
}
```

If `auth_token` is set in `config.json`, pass it as a Bearer header:

```json
{
  "mcpServers": {
    "bedrock": {
      "type": "http",
      "url": "http://127.0.0.1:18080/mcp",
      "headers": { "Authorization": "Bearer YOUR_TOKEN" }
    }
  }
}
```

## Notes

* Set `"input_mode": "background"` (the default) and leave Minecraft unminimized. The payload filters focus loss while loaded. Only `focus` explicitly requests foreground access. External launchers and URI handlers may activate their own windows.
* Set `input_mode` in the config or override `method` per action, including inside `batch`. `post` (`postmessage`) uses PostMessage for keyboard, text and mouse messages. GameInput-only controls may ignore them. Relative `look` uses GameInput because PostMessage has no relative movement message.
* `send` (`sendinput`) uses the real desktop keyboard and mouse through SendInput. Minecraft must already be in the foreground. Keep it focused until the queue finishes. No other mode falls back to `send`.
* In `background` mode, `state.input_locked` is true while another window is in the foreground. Minecraft receives MCP input while physical keyboard and mouse input stays with the other app. Bringing Minecraft to the foreground restores manual control. Switching away locks it again. The last input method remains active between calls, including during screenshots and waits. Selecting another input method disables the lock.
* Check `state.background_ready` for window setup and `state.gameinput_mouse` for recent GameInput v2 mouse reads. Tested with Bedrock 1.26.71.1 on WineGDK. Native Windows gameplay is unverified. Touch contacts are not emulated.
* Only the optional `feed` method needs a game signature and initial mouse event. Until `state.feed_ready` is true it uses background delivery. After a game update, regenerate `feed_signature` with `find_feed_signature.py` if needed.
* The DLL is gone after each game restart; call `launch` again to re-inject.
* On Linux, `launch` cannot start or inject the game when the launcher runs in a sandbox such as Flatpak, because the sandbox isolates the game's Wine server from the host.

## Build from source

Requirements: Visual Studio with the "C++ Clang tools for Windows" component and Windows SDK, CMake 4.3+, Ninja, and Git.

From Developer PowerShell for VS:

```powershell
cmake --preset relwithdebinfo
cmake --build --preset relwithdebinfo
```

Build outputs are generated in `build\relwithdebinfo\`. Close Minecraft before rebuilding, as the loaded DLL will be locked.

On Linux, the same CMake project builds only the host (requires a C++20 compiler, CMake 4.3+, Ninja, and Git):

```bash
cmake -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/native
```

## Credits

* [spyglass](https://github.com/EndstoneMC/spyglass)

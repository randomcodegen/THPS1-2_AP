# THPS1+2 Archipelago

An Archipelago world and in-game client for Tony Hawk's Pro Skater 1 + 2 on PC.

Shuffles park access, mission unlocks and trick categories with optional gaps, stat points, VV symbols, challenges and Skate Shop checks.  
The Windows client runs inside the game through UE4SS and uses APCpp to connect to the Archipelago server.

## Install the APWorld

1. Install [Archipelago 0.6.7 or later](https://github.com/ArchipelagoMW/Archipelago/releases) and download `thps12.apworld` and `thps12-ue4ss.zip` from the latest [THPS1+2 release page](https://github.com/randomcodegen/THPS1-2_AP/releases/latest)
2. Open `ArchipelagoLauncher.exe`, click **Install APWorld**, and select `thps12.apworld`  
You can also copy the `.apworld` file directly into `C:\ProgramData\Archipelago\custom_worlds`


## Create a player YAML

1. In the Archipelago Launcher, click **Generate Template Options**
2. Copy `Tony Hawk's Pro Skater 1 + 2.yaml` from `Players/Templates` to `Players`
3. Open the copy in a text editor and edit the settings

## Generate and host a multiworld

1. Put your YAMLs directly in the generator's `Players` folder if you haven't done so yet
2. Click **Generate** in the Archipelago Launcher or run `ArchipelagoGenerate.exe`
3. Find the generated `AP_<seed>.zip` in Archipelago's `output` folder.
3. To host online, upload that ZIP on the [Archipelago Host Game page](https://archipelago.gg/uploads), select **Create Room**, and share the room link.  
To self-host, open `ArchipelagoServer.exe`, select the ZIP, and leave the server window open.

## Install the client and connect

With THPS1+2 closed, extract `thps12-ue4ss.zip` into the game's `Base/Binaries/Win64` directory next to `THPS12.exe`.  
With the Archipelago room running, launch the game from Steam or Epic Games Launcher.

Archipelago tries the last server and slot before starting the game.  
If it needs connection settings or the attempt fails, the game holds at the startup intermission with the F10 console open in an isolated AP profile.  
In F10, set the address and your exact slot name, then connect. Use `/password <password>` before `/connect` if the room requires one.

```text
/server archipelago.gg:12345
/slot MySkater
/connect
```

The title screen appears once the current profile synchronizes.  
If a connection at startup selects a different save, the Windows Steam client closes and relaunches through Steam to open it.

Use `/port 38331` to update just the port in the saved server address, then run `/connect` to use it.

To play a regular career, use `--disable-ue4ss` in the game's Steam Launch Options.  
`Launch Archipelago.cmd` is available for troubleshooting startup on Windows with Steam.

### Epic Games Store

Use the same client ZIP and extract it into `Base/Binaries/Win64` next to the `THPS12.exe`.

### Steam on Linux and Steam Deck

Extract the same client ZIP next to `THPS12.exe`. In the game's Steam properties,
enable Proton under **Compatibility** and add the DLL override in **Launch Options**.

```sh
WINEDLLOVERRIDES="dwmapi=n,b" %command%
```

The override loads the bundled UE4SS proxy under Wine. [UE4SS Proton discussion](https://github.com/UE4SS-RE/RE-UE4SS/issues/1189)

Press **Play** and use F10 to connect if prompted.  
When the console says **AP save ready**, close the game, wait for Steam to show **Play**, then open it again to load the prepared save.  
For a password-protected room, enter the password again in F10 after relaunching.


# For Developers

## Package the APWorld

From the repository root, run with Python 3.12

```powershell
python tools/package_world.py
```

The script creates `dist/thps12.apworld` from the checked-in world files using Python's standard library.  

Edit [location_logic.json](worlds/thps12/location_logic.json) for goals, gaps, collectibles and Street/Park/Vert stat layouts.  
Edit [challenge_logic.json](worlds/thps12/challenge_logic.json) for challenge rules.  
Repackage the world and generate a new seed to apply edits.  
Update the APWorld and client together and generate a new seed before connecting with the current client or tracker.

## Build the client

Use 64-bit Windows, Git, Python 3.12 on your PATH, CMake 3.24 or later, and Visual Studio
2022 with the Desktop development with C++ workload and a Windows SDK.  
The pinned UE4SS header checkout needs GitHub credentials with Unreal source access.

From the repository root, fetch the pinned dependencies in PowerShell.  
Stop if a fetch or checkout command fails.

```powershell
New-Item -ItemType Directory -Force references/UE4SS | Out-Null
git clone https://github.com/randomcodegen/APCpp.git references/APCpp
git -C references/APCpp checkout 669e1a090b75f7a735e3b6c52cc33e3fab23f3bb
git -C references/APCpp submodule update --init --recursive

git clone https://github.com/TsudaKageyu/minhook.git references/MinHook
git -C references/MinHook checkout c3fcafdc10146beb5919319d0683e44e3c30d537

$pin = Get-Content client/ue4ss/dependency.json -Raw | ConvertFrom-Json
git clone $pin.repository references/UE4SS/current
git -C references/UE4SS/current checkout $pin.commit
git -C references/UE4SS/current -c url.https://github.com/.insteadOf=git@github.com: submodule update --init deps/first/Unreal
git clone https://github.com/ocornut/imgui.git references/UE4SS/imgui
git -C references/UE4SS/imgui checkout $pin.header_dependencies.imgui
git clone https://github.com/UE4SS-RE/ImGuiColorTextEdit.git references/UE4SS/textedit
git -C references/UE4SS/textedit checkout $pin.header_dependencies.textedit
git clone https://github.com/fmtlib/fmt.git references/UE4SS/fmt
git -C references/UE4SS/fmt checkout $pin.header_dependencies.fmt

$archive = 'references/UE4SS/dev-83330635.zip'
Invoke-WebRequest -Uri $pin.archive -OutFile $archive
if ((Get-FileHash $archive).Hash.ToLowerInvariant() -ne $pin.archive_sha256) {
    throw 'UE4SS archive hash mismatch'
}
Expand-Archive $archive references/UE4SS/sdk-83330635
```

Configure, build and package the x64 Release client.

```powershell
$python = (Get-Command python.exe).Source
cmake -S . -B build/ue4ss -G "Visual Studio 17 2022" -A x64 "-DPython3_EXECUTABLE=$python"
cmake --build build/ue4ss --config Release --parallel 4
python tools/package_native.py
```

CMake applies the Wine root-certificate fix to APCpp's bundled IXWebSocket, verifies the
UE4SS revision, and creates its import library from the pinned runtime.

The packager produces `dist/thps12-ue4ss.zip` with the client, loader, launcher and bundled dependency licenses.  
See [dependency sources](docs/SOURCES.md).

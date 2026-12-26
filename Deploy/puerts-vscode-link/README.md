# PuerTS Tool VSCode Extension

Open or reveal a Blueprint from the generated TS interface. Existing assetPath constants are also recognized.

```ts
export interface BP_Player extends UE.Game.Player.BP_Player.BP_Player_C {}
```

It also adds a PuerTS type declaration hover. When TypeScript can resolve a variable's type, hover on the symbol to preview the corresponding declaration from generated declaration files such as `ue.d.ts`.

If the declaration is too long, use the hover links:

- `Peek Declaration`: opens VSCode's inline peek panel at the declaration location.
- `Open Declaration`: opens the declaration file directly.

## DTS API Completion

When writing TypeScript, this extension indexes `Typing/**/*.d.ts` and adds PuerTS API suggestions directly to VSCode IntelliSense. It supports regular names, camel-case fragments, abbreviations, and multiple words.

```ts
get controller
```

can suggest `UE.GameplayStatics.GetPlayerController`. When writing a member expression such as `UE.GameplayStatics.Get...`, it only suggests members of that type and inserts the member name instead of duplicating the receiver. The index is rebuilt when a declaration file under `Typing` changes.

The extension also scans PuerTSTool framework helper files and provides helper completions. By default it scans:

```json
"puertsTool.apiScanFolders": ["TypeScript/Framework/Misc"],
"puertsTool.apiScanExcludes": ["TypeScript/Framework/Misc/LogExt/**"]
```

It supports exported functions and static methods on exported classes. For example, typing:

```ts
GetWorld
```

can suggest `PuerTS API -> Misc.GetWorld()` and insert:

```ts
Misc.GetWorld()
```

This helper completion does not add imports automatically, so mixin files should already import `Misc`.

To add more framework API folders, open VSCode Settings and search for `PuerTS Tool`, or add workspace settings such as:

```json
"puertsTool.apiScanFolders": [
    "TypeScript/Framework/Misc",
    "TypeScript/Framework/UI",
    "TypeScript/Framework/Gameplay"
],
"puertsTool.apiScanExcludes": [
    "TypeScript/Framework/Misc/LogExt/**",
    "TypeScript/Framework/**/__tests__/**"
]
```

## Package

Run `PackageVSIX.bat` in this directory. The script compiles the extension and writes a `.vsix` using the extension `name` and `version` from `package.json`.

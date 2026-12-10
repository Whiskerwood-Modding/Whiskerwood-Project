# Materials

In Whiskerwood mods, materials should be created as **Material Instances** of the game's existing materials rather than new standalone Materials. Reusing the game's existing materials ensures your mod is compatible on all platforms where the game is released. It also enables Whiskerwood features such as lighting, shadows, heat view, and seasonal effects on your materials.

## Creating a material

1. Find a vanilla material that fits how you plan to use your mesh (see [Choosing a parent material](#choosing-a-parent-material)).
2. Right-click this material in the Content Browser and select **Create Material Instance**.
3. Save this new Material Instance in your mod folder.
4. On this Material Instance, adjust only **texture, scalar, and vector parameters**. Do not adjust *Static Switch Parameters* or *Material Property Overrides*. If these are adjusted, Unreal Engine will compile new shaders instead of reusing those of the parent material.
5. Assign this Material Instance to your mesh. This can also be done via Blueprint at runtime. Dynamic Material Instances can also be used at runtime to change parameters in the same way.

> [!NOTE]
> Usually, when you import a mesh (whether FBX or glTF), a standalone `Material` is created. Replace the mesh's material slot with your Material Instance and delete the generated standalone `Material` from your mod folder so it doesn't get cooked into the `.pak`.

## Choosing a parent material

Open a similar preexisting game asset to determine what material to use as a parent (a building, floor, skeletal mesh, translucent overlay, particle effect, etc.). This ensures the parent has the right blend mode, features, and shader support.

Most opaque architectural assets are derived from the `M_VividBasis` family. This family includes variations such as `MI_VividBasis_Building`, `MI_VividBasis_Bonfire`, and `MI_VividBasis_Stoneslab`, which include the heat view overlay and, on some instances, winter snow or colour tinting. Open a candidate parent material in the editor to inspect its available parameters and features.

> [!TIP]
> - You can tweak parameters on the game's vanilla materials in the editor to see what each one does. Cooked game assets are read-only, so your changes cannot be saved, won't affect your mod, and reset when you restart the editor.
> - To preview parameter changes more easily, drag a cube into the level, apply the material to it, and move the material window to another screen or beside the viewport so you can watch it update live.

Make sure the **usage flags** of the parent material correspond to how your mesh is rendered. Shaders are shipped with the game based on the usage flags enabled on each parent material (static mesh, instanced static mesh, Nanite, skeletal mesh, Niagara). Grid building components are automatically instanced by Whiskerwood unless tagged `gridactor_no_instancing`, so components of grid buildings need a parent material with instanced static mesh usage.

## Textures

`ORM` textures pack **Ambient Occlusion** in the **R** channel, **Roughness** in the **G** channel, and **Metallic** in the **B** channel. If you only have a roughness map, set the **R** channel to white and the **B** channel to black.

Check the `ORM` texture of the parent material in the editor to see how **sRGB** and compression are set (some vanilla `ORM` textures have sRGB enabled with `Default` compression while others are linear). If the sRGB setting does not match how your texture was created, roughness values will be incorrect.

Normal maps use standard settings: **sRGB off** and `Normalmap` compression.

## Example

An example of this can be found in `Content/Mods/PrettierPath`. Its cobblestone material is a Material Instance of the game's stone slab material with only textures and colour tint adjusted. No standalone `Material` assets exist in the mod folder.

## Checking your cooked mod

After completing a cook (*Cook & Install* or packaging), check that no custom shaders were cooked into `Saved/Cooked/Windows/Whiskerwood/Content/Mods/<YourMod>`:

**PowerShell (Windows):**
```powershell
Get-ChildItem "Saved\Cooked\Windows\Whiskerwood\Content\Mods\MyMod" -Recurse -Include *.uexp | Select-String -Pattern PCD3D_SM -SimpleMatch -List | Select-Object Filename
```

**Bash (Linux):**
```bash
grep -rla "PCD3D_SM" Saved/Cooked/Windows/Whiskerwood/Content/Mods/MyMod --include="*.uexp"
```

If no result is displayed, no custom shaders were shipped with your mod. Results will display if a standalone `Material` was cooked, a Material Instance with static switches or property overrides was created, or an old file is left over from a previous cook.

## Why are only Material Instances supported?

Custom `Material` assets and Material Instances with static switches or property overrides compile new shaders into the mod. Since the modkit only cooks shaders for Windows, those materials have no shaders on other platforms and fall back to Unreal's default grey material.

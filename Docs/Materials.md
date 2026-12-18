# Materials

For most Whiskerwood mods, create materials as **Material Instances** of the game's existing materials rather than new standalone Materials. Reusing the game's materials automatically gives your meshes Whiskerwood's lighting, shadows, heat view overlay, and seasonal effects, while keeping cooks fast and mod files small.

Standalone custom Materials are also supported when Material Instances cannot do what you need (see [Custom materials](#custom-materials)).

## Creating a Material Instance

1. Find a vanilla material that fits how you plan to use your mesh (see [Choosing a parent material](#choosing-a-parent-material)).
2. Right-click this material in the Content Browser and select **Create Material Instance**.
3. Save this new Material Instance in your mod folder.
4. On this Material Instance, adjust **texture, scalar, and vector parameters**. Avoid changing *Static Switch Parameters* or *Material Property Overrides* unless needed, as doing so compiles new shaders into your mod instead of reusing the parent material's.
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

## Custom materials

If none of the game's existing materials can achieve the effect you need, you can create a standalone `Material` asset in your mod folder.

Keep in mind:
- Custom materials do not automatically inherit Whiskerwood's built-in features such as heat view overlay or winter snow.
- Compiling custom shaders increases cook time and mod size.
- Enable the **Usage** flags your mesh needs (for example, *Used with Instanced Static Meshes* for grid building components unless tagged `gridactor_no_instancing`, or *Used with Skeletal Mesh* / *Used with Niagara*). Missing usage flags cause the material to fall back to Unreal's default grey material in-game.
- Cook your mod through **WWModTools** (*Cook & Install* or the `WWModCook` commandlet) so shaders are cooked for every platform the game supports.

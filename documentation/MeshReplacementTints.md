# Tints of mesh replacements

Games often reuse one mesh in several colors: the same boulder is brown in a desert, red in a canyon and nearly black
on a volcano, and only its vertex colors differ. Remix knows a mesh by its geometry, so all of them get the same mesh
replacement. A replacement that says which color it was made for is tinted for the others.

## For mod authors

Add one attribute to the mesh's root prim in the mod:

```
over "mesh_0123456789ABCDEF" (
    prepend references = @./models/boulder.usd@
)
{
    custom color3f remix_made_for_vertex_color = (0.86, 0.86, 0.86)
}
```

The value is the mean of the vertex colors of the game's mesh the replacement was made for, as the game stores them,
from 0 to 1. A mesh without vertex colors is white. Without the attribute nothing is tinted.

Variants with a texture of their own need no tint. The name `mesh_<hash>` holds the color texture's hash as well, so a
replacement under that name is only used for the mesh with that texture.

## How it works

- `D3D9Rtx::computeHash` reads the mean vertex color of a mesh on the geometry workers, along with its hashes
  (`GeometryHashes::meanVertexColor`). It is part of no hash.
- `UsdMod` reads the attribute into `AssetReplacement::madeForVertexColor`.
- `vertex_color_tint::between` divides the two colors, channel by channel, and turns the result into a factor for the
  linear albedo. A channel is at most 1, so a variant brighter than the mesh the replacement was made for is not
  brightened.
- `SceneManager::applyReplacementColor` puts the factor into the instance's texture factor, where the color variation
  of replacement plants goes as well. Parts of the replacement without a material of their own keep the look of the
  game's draw and are not tinted.

Objects of the Remix API have no mean vertex color, so their replacements are not tinted.

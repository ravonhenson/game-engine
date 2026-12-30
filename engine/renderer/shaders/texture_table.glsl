// A page holds all five glTF maps for 256 materials. The renderer binds a
// complete immutable page and the selected object supplies a page-local base.
#ifdef INDEXED_TEXTURES
#extension GL_EXT_nonuniform_qualifier : require
layout(location=10) flat in uint mapBase;
layout(set=3,binding=0) uniform sampler2D materialMaps[1280];
#define albedo      materialMaps[nonuniformEXT(mapBase)]
#define normals     materialMaps[nonuniformEXT(mapBase+1u)]
#define metalRough  materialMaps[nonuniformEXT(mapBase+2u)]
#define occlusion   materialMaps[nonuniformEXT(mapBase+3u)]
#define emissiveMap materialMaps[nonuniformEXT(mapBase+4u)]
#else
layout(set=1,binding=0) uniform sampler2D albedo;
#ifdef SURFACE_TEXTURES
layout(set=1,binding=1) uniform sampler2D normals;
layout(set=1,binding=2) uniform sampler2D metalRough;
layout(set=1,binding=3) uniform sampler2D occlusion;
layout(set=1,binding=4) uniform sampler2D emissiveMap;
#endif
#endif

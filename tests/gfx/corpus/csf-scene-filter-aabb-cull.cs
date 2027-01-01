/*{
  "CREDIT": "ossia team",
  "ISFVSN": "2",
  "MODE": "COMPUTE_SHADER",
  "DESCRIPTION": "Per-draw AABB frustum culling. Reads the local-space AABB stamped by ScenePreprocessor into `per_draw_bounds` alongside each PerDraw's model matrix, transforms the box to world space via Arvo's algorithm (3 abs + 3 mat3-vec3 multiplies — no 8-corner fan-out), and tests against the 6 frustum planes extracted from the camera's viewProjection. Filtered-out draws become zero-index no-ops in indirect_draw_cmds; downstream rasterizer reads the cmd, sees indexCount=0, and emits no work (O(1) per culled slot). Meshes whose source didn't compute bounds (empty aabb at flatten time) are stamped with a ±FLT_MAX infinite box by the preprocessor, so they survive culling — safe default for procedural / GPU-generated geometry. Skinned draws (PerDraw.skeleton_offset is not 0xFFFFFFFF) are always kept: their box is that of the unposed mesh, and the pose can carry the character out of it. Use `padding` to expand the frustum in world units when you expect the origin-based motion-vector camera to drift between this frame and the render frame (shadow-cascade stability, TAA jitter). Invert for debug: renders everything that WOULD have been culled. Rewrites the scene's indirect_draw_cmds in place (a read_write auxiliary of the scene input, same name, so the rasterizer after it needs no extra cable); the engine gives this node a private copy of the buffer, so a filter on one branch leaves the other consumers of the same Scene Preprocessor untouched.",
  "CATEGORIES": ["3D", "Scene", "Filter", "Culling"],

  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry",
      "ATTRIBUTES": [],
      "AUXILIARY": [
        { "NAME": "indirect_draw_cmds", "ACCESS": "read_write",
          "LAYOUT": [ { "NAME": "cmds", "TYPE": "DrawIndexedCmd[]" } ]
        },
        { "NAME": "per_draws", "ACCESS": "read_only",
          "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ]
        },
        { "NAME": "per_draw_bounds", "ACCESS": "read_only",
          "LAYOUT": [ { "NAME": "data", "TYPE": "PerDrawBounds[]" } ]
        },
        { "NAME": "scene_counts", "TYPE": "storage", "ACCESS": "read_only",
          "LAYOUT": [
            { "NAME": "light_count",    "TYPE": "uint" },
            { "NAME": "material_count", "TYPE": "uint" },
            { "NAME": "draw_count",     "TYPE": "uint" },
            { "NAME": "_pad0",          "TYPE": "uint" }
          ]
        },
        { "NAME": "camera", "TYPE": "uniform", "ACCESS": "read_only",
          "LAYOUT": [
            { "NAME": "view",           "TYPE": "mat4" },
            { "NAME": "projection",     "TYPE": "mat4" },
            { "NAME": "viewProjection", "TYPE": "mat4" },
            { "NAME": "cameraPosition", "TYPE": "vec4" },
            { "NAME": "renderSize",     "TYPE": "vec4" },
            { "NAME": "params",         "TYPE": "vec4" }
          ]
        }
      ]
    },

    { "NAME": "padding", "TYPE": "float",
      "DEFAULT": 0.0, "MIN": 0.0, "MAX": 1000.0,
      "LABEL": "Frustum padding",
      "DESCRIPTION": "World-space distance to expand every frustum plane inward. Use to keep draws whose bounding box is near the frustum boundary across motion-vector or shadow-cascade jitter. 0 = tight culling."
    },
    { "NAME": "invert", "TYPE": "long", "DEFAULT": 0,
      "VALUES": [0, 1],
      "LABELS": ["Keep visible", "Keep culled"],
      "LABEL": "Invert",
      "DESCRIPTION": "Debug helper: when set, renders everything that WOULD have been culled instead of everything visible."
    },
    { "NAME": "enabled", "TYPE": "long", "DEFAULT": 1,
      "VALUES": [0, 1],
      "LABELS": ["Disabled (pass-through)", "Enabled"],
      "LABEL": "Enabled",
      "DESCRIPTION": "When disabled the node leaves indirect_draw_cmds unchanged — useful to A/B-test culling cost without rewiring the graph."
    }
  ],


  "TYPES": [
    { "NAME": "DrawIndexedCmd", "LAYOUT": [
        { "NAME": "indexCount",   "TYPE": "uint" },
        { "NAME": "instanceCount","TYPE": "uint" },
        { "NAME": "firstIndex",   "TYPE": "uint" },
        { "NAME": "baseVertex",   "TYPE": "int"  },
        { "NAME": "baseInstance", "TYPE": "uint" }
    ] },
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model",           "TYPE": "mat4" },
        { "NAME": "normal",          "TYPE": "mat4" },
        { "NAME": "material_index",  "TYPE": "uint" },
        { "NAME": "tag_hash",        "TYPE": "uint" },
        { "NAME": "transform_slot",  "TYPE": "uint" },
        { "NAME": "skeleton_offset", "TYPE": "uint" }
    ] },
    { "NAME": "PerDrawBounds", "LAYOUT": [
        { "NAME": "aabb_min", "TYPE": "vec4" },
        { "NAME": "aabb_max", "TYPE": "vec4" }
    ] }
  ],

  "PASSES": [
    { "LOCAL_SIZE": [64, 1, 1],
      "EXECUTION_MODEL": { "TYPE": "1D_BUFFER", "TARGET": "$COUNT_indirect_draw_cmds" }
    }
  ]
}*/

// Extract six inward-pointing frustum planes (Gribb/Hartmann) from a
// row-major viewProjection stored column-major in GLSL. Planes are
// normalised so `padding` is interpreted as a world-space distance.
void extractFrustumPlanes(mat4 vp, out vec4 planes[6])
{
    vec4 r0 = vec4(vp[0][0], vp[1][0], vp[2][0], vp[3][0]);
    vec4 r1 = vec4(vp[0][1], vp[1][1], vp[2][1], vp[3][1]);
    vec4 r2 = vec4(vp[0][2], vp[1][2], vp[2][2], vp[3][2]);
    vec4 r3 = vec4(vp[0][3], vp[1][3], vp[2][3], vp[3][3]);

    planes[0] = r3 + r0; // left
    planes[1] = r3 - r0; // right
    planes[2] = r3 + r1; // bottom
    planes[3] = r3 - r1; // top
    // Depth-bounding planes. Under standard-Z OpenGL NDC r3+r2 is
    // near and r3-r2 is far; under reverse-Z (what score uses, see
    // Gfx/Graph/CameraMath.hpp:setReverseZPerspective) the labels
    // swap. The set of 6 planes bounds the same frustum either way,
    // and the half-space test below is symmetric over all 6 — the
    // result is depth-convention-independent.
    planes[4] = r3 + r2;
    planes[5] = r3 - r2;

    for(int k = 0; k < 6; k++)
    {
        float invLen = 1.0 / length(planes[k].xyz);
        planes[k] *= invLen;
    }
}

// AABB-vs-frustum test. `worldCenter` / `worldExtents` are the half-
// extents form of the transformed AABB. For each plane we compare the
// signed distance from the center to the plane against the AABB's
// projected extent onto the plane normal — the standard tight test for
// oriented or transformed boxes.
bool aabbOutsideFrustum(vec3 c, vec3 e, vec4 planes[6], float pad)
{
    for(int k = 0; k < 6; k++)
    {
        float d = dot(planes[k].xyz, c) + planes[k].w;
        float r = dot(abs(planes[k].xyz), e);
        if(d + r < -pad)
            return true;
    }
    return false;
}

// Upstream auxes (indirect_draw_cmds, per_draws, per_draw_bounds,
// scene_counts, camera) are NESTED on the `scene` geometry input — the
// CSF framework prefixes nested-aux GLSL identifiers with the geometry
// input's name, so the bindings come through as `scene_indirect_draw_cmds`,
// `scene_per_draws`, etc. Auto-resolved by name from upstream.
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if(i >= scene_scene_counts.draw_count
       || i >= uint(scene_indirect_draw_cmds.cmds.length()))
        return;

    DrawIndexedCmd src = scene_indirect_draw_cmds.cmds[i];

    // Pass-through mode: identity copy, skip all culling math. Lets a
    // user A/B-test with/without culling by toggling the `enabled`
    // parameter without rewiring the graph.
    if(enabled == 0)
        return;

    PerDraw pd        = scene_per_draws.data[i];
    PerDrawBounds bnd = scene_per_draw_bounds.data[i];

    // Local-space AABB → center + half-extents. ScenePreprocessor writes
    // a ±FLT_MAX box for draws whose source didn't supply bounds;
    // worldExtents then overflows and every plane test returns "inside",
    // which is the intended fail-open behaviour for unknown bounds.
    vec3 localCenter  = 0.5 * (bnd.aabb_min.xyz + bnd.aabb_max.xyz);
    vec3 localExtents = 0.5 * (bnd.aabb_max.xyz - bnd.aabb_min.xyz);

    // Arvo's algorithm: world-space AABB of a transformed AABB without
    // fanning out to all 8 corners. Absolute-value of the linear part
    // of `model` gives the Jacobian magnitudes along each axis; applied
    // to the half-extents it yields the world-aligned half-extents of
    // the transformed box. ~25 ops vs ~128 for 8-corner min/max.
    vec3 worldCenter = (pd.model * vec4(localCenter, 1.0)).xyz;
    mat3 absM = mat3(abs(pd.model[0].xyz),
                     abs(pd.model[1].xyz),
                     abs(pd.model[2].xyz));
    vec3 worldExtents = absM * localExtents;

    vec4 planes[6];
    extractFrustumPlanes(scene_camera.viewProjection, planes);

    // The box is that of the mesh as it was modelled. A skeleton can move the
    // vertices anywhere, and the scene does not say how many joints a draw
    // has (only where they start), so no box of the pose can be made here.
    const bool posed = pd.skeleton_offset != 0xFFFFFFFFu;
    bool keep = posed
        || !aabbOutsideFrustum(worldCenter, worldExtents, planes, padding);
    if(invert != 0)
        keep = !keep;

    if(!keep)
    {
        scene_indirect_draw_cmds.cmds[i].indexCount    = 0u;
        scene_indirect_draw_cmds.cmds[i].instanceCount = 0u;
    }
}

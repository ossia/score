/*{
  "DESCRIPTION": "Where each point of a scene was a frame ago: the transform slot of its draw in world_transforms and world_transforms_prev, as presets/rasterizers/hybrid_surface and the path tracers read it. Red and green are 0.5 + (previous - current) in x and y; blue is 1, or 0 for a draw without a slot or a slot nothing was written to yet.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "PIPELINE_STATE": { "DEPTH_TEST": false, "CULL_MODE": "none" },
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "vec3", "NAME": "inst_translation", "SEMANTIC": "translation", "REQUIRED": false },
    { "TYPE": "vec4", "NAME": "inst_matrix0", "REQUIRED": false },
    { "TYPE": "vec4", "NAME": "inst_matrix1", "REQUIRED": false },
    { "TYPE": "vec4", "NAME": "inst_matrix2", "REQUIRED": false },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "VERTEX_OUTPUTS": [ { "TYPE": "vec4", "NAME": "v_motion" } ],
  "FRAGMENT_INPUTS": [ { "TYPE": "vec4", "NAME": "v_motion" } ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [
    { "NAME": "per_draws", "TYPE": "storage", "ACCESS": "read_only",
      "VISIBILITY": "vertex",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ]
    },
    { "NAME": "world_transforms", "TYPE": "storage", "ACCESS": "read_only",
      "VISIBILITY": "vertex",
      "LAYOUT": [ { "NAME": "data", "TYPE": "mat4[]" } ]
    },
    { "NAME": "world_transforms_prev", "TYPE": "storage", "ACCESS": "read_only",
      "VISIBILITY": "vertex",
      "LAYOUT": [ { "NAME": "data", "TYPE": "mat4[]" } ]
    }
  ],
  "TYPES": [
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model",           "TYPE": "mat4" },
        { "NAME": "normal",          "TYPE": "mat4" },
        { "NAME": "material_index",  "TYPE": "uint" },
        { "NAME": "tag_hash",        "TYPE": "uint" },
        { "NAME": "transform_slot",  "TYPE": "uint" },
        { "NAME": "skeleton_offset", "TYPE": "uint" }
    ] }
  ]
}*/

void main()
{
    isf_FragColor = vec4(v_motion.xyz, 1.0);
}

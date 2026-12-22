/*{
  "DESCRIPTION": "Writes indirect_draw_cmds_per_view for six views, the way presets/filters/scene_cull_per_view.csf does: the even views keep the scene's draws, the odd ones draw nothing. Used by GfxCubeFaceOrientation.",
  "CREDIT": "test",
  "ISFVSN": "2",
  "MODE": "COMPUTE_SHADER",
  "CATEGORIES": ["TEST"],
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry",
      "ATTRIBUTES": [],
      "AUXILIARY": [
        { "NAME": "indirect_draw_cmds", "ACCESS": "read_only",
          "LAYOUT": [ { "NAME": "cmds", "TYPE": "DrawIndexedCmd[]" } ]
        },
        { "NAME": "indirect_draw_cmds_per_view", "ACCESS": "write_only",
          "SIZE": "$COUNT_indirect_draw_cmds * 6",
          "LAYOUT": [ { "NAME": "cmds", "TYPE": "DrawIndexedCmd[]" } ]
        }
      ]
    }
  ],
  "TYPES": [
    { "NAME": "DrawIndexedCmd", "LAYOUT": [
        { "NAME": "indexCount",   "TYPE": "uint" },
        { "NAME": "instanceCount","TYPE": "uint" },
        { "NAME": "firstIndex",   "TYPE": "uint" },
        { "NAME": "baseVertex",   "TYPE": "int"  },
        { "NAME": "baseInstance", "TYPE": "uint" }
    ] }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [64, 1, 1],
      "EXECUTION_MODEL": { "TYPE": "1D_BUFFER", "TARGET": "$COUNT_indirect_draw_cmds * 6" }
    }
  ]
}*/

void main()
{
    uint n = uint(scene_indirect_draw_cmds.cmds.length());
    uint t = gl_GlobalInvocationID.x;
    if(n == 0u || t >= uint(scene_indirect_draw_cmds_per_view.cmds.length()))
        return;
    uint view = t / n;
    DrawIndexedCmd cmd = scene_indirect_draw_cmds.cmds[t - view * n];
    if(view % 2u == 1u)
        cmd.instanceCount = 0u;
    scene_indirect_draw_cmds_per_view.cmds[t] = cmd;
}

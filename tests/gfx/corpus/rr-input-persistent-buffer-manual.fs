/*{
  "DESCRIPTION": "Raw raster frame counter in a PERSISTENT storage buffer INPUT: each frame reads counter_prev, writes counter = previous + 1 and shows (count mod 16) * 16 as a grey level. MANUAL with three invocations, each with its own resource bindings, which read and write the same two.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "shown" }, { "TYPE": "vec4", "NAME": "spare" } ],
  "EXECUTION_MODEL": { "TYPE": "MANUAL", "COUNT": "3" },
  "PIPELINE_STATE": { "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none" },
  "INPUTS": [ { "NAME": "counter", "TYPE": "storage", "ACCESS": "read_write", "PERSISTENT": true, "VISIBILITY": "fragment", "LAYOUT": [ { "NAME": "value", "TYPE": "float" } ] } ]
}*/
void main()
{
    float next = counter_prev.value + 1.0;
    counter.value = next;
    float g = mod(next, 16.0) * 16.0 / 255.0;
    shown = vec4(g, g, g, 1.0);
    spare = vec4(0.0);
}

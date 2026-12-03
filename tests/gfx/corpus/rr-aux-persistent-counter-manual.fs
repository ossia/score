/*{
  "DESCRIPTION": "Raw raster frame counter in a PERSISTENT read_write AUXILIARY buffer the node owns as a ping-pong pair: each frame reads counter_prev and writes counter = previous + 1, and shows (count mod 16) * 16 as a grey level, so the grey steps by 16/255 per rendered frame. MANUAL with three invocations per frame, each with its own resource bindings: all three must read the same previous buffer and write the same current one, so the count still advances by one per frame. Wire: syn-geo-producer.cs -> this -> Window.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-AUXILIARY", "TEST-PERSISTENT", "TEST-RAW-RASTER"],
  "VERTEX_INPUTS": [
    { "TYPE": "vec4", "NAME": "position" }
  ],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [
    { "TYPE": "vec4", "NAME": "shown" },
    { "TYPE": "vec4", "NAME": "spare" }
  ],
  "AUXILIARY": [
    {
      "NAME": "counter",
      "ACCESS": "read_write",
      "PERSISTENT": true,
      "LAYOUT": [
        { "NAME": "value", "TYPE": "float" }
      ]
    }
  ],
  "EXECUTION_MODEL": { "TYPE": "MANUAL", "COUNT": "3" },
  "PIPELINE_STATE": {
    "DEPTH_TEST": false,
    "DEPTH_WRITE": false,
    "CULL_MODE": "none"
  },
  "INPUTS": []
}*/

void main()
{
    // counter_prev is last frame's buffer (read-only), counter this frame's.
    // Every fragment reads the same previous value and writes the same
    // previous + 1, so the write is race-free.
    float next = counter_prev.value + 1.0;
    counter.value = next;
    float g = mod(next, 16.0) * 16.0 / 255.0;
    shown = vec4(g, g, g, 1.0);
    spare = vec4(0.0);
}

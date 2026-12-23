/*{
  "DESCRIPTION": "One pixel per output, so one fragment per draw. shown: 8 x the number of frames its PERSISTENT image went through in red, what feedback holds in green, what upstream holds in blue. draws: 4 x the number of draws so far.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "shown" }, { "TYPE": "vec4", "NAME": "draws" } ],
  "OUTPUTS": [
    { "NAME": "shown", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 1, "HEIGHT": 1 },
    { "NAME": "draws", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 1, "HEIGHT": 1 }
  ],
  "AUXILIARY": [ { "NAME": "tally", "ACCESS": "read_write", "LAYOUT": [ { "NAME": "value", "TYPE": "float" } ] } ],
  "INPUTS": [ { "NAME": "feedback", "TYPE": "image" }, { "NAME": "upstream", "TYPE": "image" }, { "NAME": "history", "TYPE": "image", "ACCESS": "read_write", "PERSISTENT": true, "FORMAT": "r32f" } ],
  "PIPELINE_STATE": { "VERTEX_COUNT": 3, "TOPOLOGY": "triangles", "CULL_MODE": "none", "BLEND": false, "DEPTH_TEST": false, "DEPTH_WRITE": false, "DEPTH_COMPARE": "always" }
}*/
void main()
{
    float n = tally.value + 1.0;
    tally.value = n;
    float frames = imageLoad(history_prev, ivec2(0)).r + 1.0;
    imageStore(history, ivec2(0), vec4(frames));
    shown = vec4(mod(frames, 32.0) * 8.0 / 255.0, texture(feedback, vec2(0.5)).r, texture(upstream, vec2(0.5)).r, 1.0);
    draws = vec4(vec3(n * 4.0 / 255.0), 1.0);
}

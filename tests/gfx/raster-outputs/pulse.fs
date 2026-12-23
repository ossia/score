/*{
  "DESCRIPTION": "One pixel per output, so one fragment per draw. shown: RENDERSIZE in red and green. draws: 4 x the number of draws so far that saw the event.",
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
  "INPUTS": [ { "NAME": "hit", "TYPE": "event" }, { "NAME": "feedback", "TYPE": "image" }, { "NAME": "upstream", "TYPE": "image" } ],
  "PIPELINE_STATE": { "VERTEX_COUNT": 3, "TOPOLOGY": "triangles", "CULL_MODE": "none", "BLEND": false, "DEPTH_TEST": false, "DEPTH_WRITE": false, "DEPTH_COMPARE": "always" }
}*/
void main()
{
    float n = tally.value + (hit ? 1.0 : 0.0);
    tally.value = n;
    shown = vec4(RENDERSIZE / 255.0, 0.0, 1.0);
    draws = vec4(vec3(n * 4.0 / 255.0), 1.0);
}

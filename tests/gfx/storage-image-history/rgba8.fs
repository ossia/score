/*{
  "DESCRIPTION": "Shows what the previous frame wrote in a PERSISTENT storage image of the render size, and writes white.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "history", "TYPE": "image", "ACCESS": "read_write", "PERSISTENT": true, "FORMAT": "rgba8" } ]
}*/
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    gl_FragColor = vec4(imageLoad(history_prev, p).rgb, 1.0);
    imageStore(history, p, vec4(1.0));
}

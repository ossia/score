/*{
  "DESCRIPTION": "An ISF with a storage image of its own declared 1048576 x 4, past every device's TextureSizeMax: the renderer clamps it. Paints green when imageSize reports a clamped width and the declared height, red otherwise.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "CATEGORIES": ["TEST"],
  "INPUTS": [
    { "NAME": "scratch", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba8", "VISIBILITY": "fragment",
      "WIDTH": 1048576, "HEIGHT": 4 }
  ]
}*/

void main()
{
    ivec2 s = imageSize(scratch);
    gl_FragColor = s.x >= 1024 && s.x < 1048576 && s.y == 4 ? vec4(0.0, 1.0, 0.0, 1.0)
                                                           : vec4(1.0, 0.0, 0.0, 1.0);
}

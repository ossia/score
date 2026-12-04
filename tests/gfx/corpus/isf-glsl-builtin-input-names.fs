/*{
  "DESCRIPTION": "Inputs named after GLSL built-in functions. SPIRV-Cross renames such names in the GLSL it writes for OpenGL, while the reflection keeps them, so on OpenGL their values never reached the shader. Used by GfxGlslBuiltinInputNames: renders red on every backend.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "CATEGORIES": ["TEST"],
  "INPUTS": [
    { "NAME": "noise", "TYPE": "float", "DEFAULT": 1.0 },
    { "NAME": "step", "TYPE": "color", "DEFAULT": [1.0, 0.0, 0.0, 1.0] }
  ]
}*/
void main()
{
    isf_FragColor = vec4(noise * step.r, step.g, step.b, 1.0);
}

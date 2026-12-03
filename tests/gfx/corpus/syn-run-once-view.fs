/*{
  "DESCRIPTION": "RUN_ONCE test: shows its input as it is. The shader under test draws into this one's input render target, which is the target the render list may leave untouched.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "CATEGORIES": ["TEST"],
  "INPUTS": [
    { "NAME": "inputImage", "TYPE": "image" }
  ]
}*/

void main()
{
    gl_FragColor = IMG_NORM_PIXEL(inputImage, isf_FragNormCoord);
}

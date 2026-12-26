/*{
    "PASSES": [
        {},
        { "TARGET": "bufA" },
        { "TARGET": "bufB" },
        {}
    ]
}*/
void main()
{
  if(PASSINDEX == 0)
    gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0);
  else if(PASSINDEX == 1)
    gl_FragColor = vec4(0.0, 1.0, 0.0, 1.0);
  else if(PASSINDEX == 2)
    gl_FragColor = vec4(0.0, 0.0, 1.0, 1.0);
  else
    gl_FragColor = vec4(
        IMG_NORM_PIXEL(bufA, isf_FragNormCoord).rgb
            + IMG_NORM_PIXEL(bufB, isf_FragNormCoord).rgb,
        1.0);
}

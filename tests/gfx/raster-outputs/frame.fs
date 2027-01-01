/*{
  "DESCRIPTION": "8 x the frame number in red.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "INPUTS": []
}*/
void main() { gl_FragColor = vec4(mod(float(FRAMEINDEX), 32.0) * 8.0 / 255.0, 0.0, 0.0, 1.0); }

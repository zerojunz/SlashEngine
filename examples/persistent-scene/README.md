# Persistent scene

A small 3D scene showing `scene3d::Renderer`'s persistent GPU scene handles and single-draw
`ModelInstances3D` instancing:

- `pillars` (`ModelInstances3D`) resolves `props/pillar.model.json` once and draws all visible
  instances with a single persistent multi-instance handle while `frame.capture`'s `drawn.meshes`
  still counts each visible instance.
- `beacon` moves between captures so only its persistent slot updates while the stationary pillars
  remain untouched on the device.
- Shrinking `visible_instance_count` from `3` to `2` updates the multi-instance handle in place and
  changes `drawn.meshes` from `4` (1 beacon + 3 pillars) to `3` (1 beacon + 2 pillars).

Run headless:

```bash
slash-cli rpc --project examples/persistent-scene < examples/persistent-scene/calls.jsonl
```

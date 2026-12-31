# Realistic face

Shows the pinned face data manifest (`data.list`), the stand-in head used when
real data is not installed (or when `SLASH_FACE_DATA=stand_in` is set), and its
surface, mode and landmark layout.

To install the real face datasets (ICT FaceKit Light and Momentum Human Rig)
into `~/.slash/data/` (or `$SLASH_DATA_DIR`), run:

```sh
slash-cli data install face
```

Inspect what is installed with:

```sh
slash-cli data list
```

Fit a 3D head scan onto the standard head base with `face.fit`:

```sh
slash-cli call face.fit '{"scan":"scans/head.glb","name":"Hero","maps":{"albedo":"scans/albedo.png","normal":"scans/normal.png","displacement":"scans/disp.png"}}'
```

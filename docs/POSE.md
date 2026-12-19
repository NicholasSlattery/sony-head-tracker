# Windows direction preview

Home shows the 3D preview while tracking or running **Try demo**. The demo
uses simulated motion. Open **Front** to see the headset turn in the same
direction as you, or **Above** for an overhead compass. The corner button
switches between normal and enlarged views.

![WH-1000XM5 preview with a simulated turn 33 degrees left and 9 degrees up](windows-direction.png)

The arrow shows yaw relative to the last recenter. The caption describes
yaw and pitch in whole degrees. The three meters include roll and show
tenths of a degree. They use the filtered, mapped angles before OpenTrack
gain and dead zone. This is head orientation, not eye gaze. To correct
unexpected directions, use **Calibration → Check movement**.

The preview only loads local resources embedded in the executable. Windows
reduced motion keeps the 3D object still while the arrow and readings update.
If WebGL is unavailable, the direction indicator works by itself.

## Models

The [WH-1000XM5](https://sketchfab.com/3d-models/sony-wh-1000xm5-6012e71450874d7594968a607d9fffce)
uses a simplified model by Angelica_Andreasson under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The adaptation
includes new ear cup shells, grilles, materials and detailing. See
[third-party notices](../THIRD_PARTY_NOTICES.txt).

The other five models are original approximations. They are intended for
visualizing orientation. They are not manufacturer scans or dimensioned CAD.
The reference products are [WH-1000XM6](https://electronics.sony.com/audio/headphones/headband/p/wh1000xm6-b),
[ULT WEAR](https://electronics.sony.com/audio/headphones/all-headphones/p/whult900n-b),
[WF-1000XM5](https://electronics.sony.com/audio/headphones/truly-wireless-earbuds/p/wf1000xm5-b),
[WF-1000XM6](https://electronics.sony.com/audio/headphones/truly-wireless-earbuds/p/wf1000xm6-b)
and [LinkBuds S](https://electronics.sony.com/audio/headphones/truly-wireless-earbuds/p/wfls900n-b).
Selection uses the device name. Unrecognized or hidden names and the demo
use the XM5 over-ear shape by default.

## Rebuilding the meshes

Normal builds use the checked-in `ui/pose-data.js`. To regenerate it,
use the original GLB from the [source asset directory](https://github.com/AiwanSpartan/headset-studio/tree/main/assets/models/sony-wh-1000xm5/source)
as `build/asset-research/xm5.glb`. The generator verifies the input hash.
In a Python environment with NumPy, SciPy, trimesh 5.2.5, NetworkX and
fast-simplification 0.2.0, run the following from the project root.

```sh
python tools/pose_models.py
node tests/pose.cjs
```

The generator packs indexed triangle meshes for direct upload to WebGL.
Each vertex has three signed 16-bit position components, a signed byte
normal per axis and an unsigned material ID. The viewer caches only
the models selected during the session.

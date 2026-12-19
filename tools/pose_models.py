"""Build the offline Windows pose meshes. See docs/POSE.md for sources and licenses."""
import base64
import hashlib
from pathlib import Path
import struct
import sys

import numpy as np
import trimesh

ROOT = Path(__file__).resolve().parents[1]
SOURCES = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/asset-research"
PAD, BODY, EDGE, BRASS, INK, LIGHT, MESH = range(1, 8)
models = {}


def load(name, digest):
    path = SOURCES / name
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError("Unexpected source file " + name)
    return trimesh.load(path, force="scene")


def pack(name, parts):
    # 10 bytes per vertex: XYZ, normal, material. The renderer uploads these
    # bytes directly to the GPU. No texture or external asset requests.
    count = 0
    data = []
    indices = []
    for mesh, material in parts:
        v = mesh.vertices
        if not np.isfinite(v).all() or np.abs(v).max() >= 8:
            raise ValueError(name)
        packed = np.zeros((len(v), 10), dtype=np.uint8)
        packed[:, :6] = np.round(v * 4096).astype("<i2").view(np.uint8)
        normals = mesh.vertex_normals
        if material == MESH and name == "xm5":
            normals = np.broadcast_to([-.971 * np.sign(v[0,0]), .238, 0], v.shape)
        packed[:, 6:9] = np.round(normals * 127).astype("i1").view("u1")
        packed[:, 9] = material
        data.append(packed.tobytes())
        indices.append(mesh.faces + count)
        count += len(v)
    assert count < 65536
    triangles = np.concatenate(indices)
    blob = struct.pack("<I", count) + b"".join(data) + triangles.astype("<u2").tobytes()
    print(name, count, "vertices", len(triangles), "faces")
    models[name] = base64.b64encode(blob).decode("ascii")


def tilt_cup(mesh):
    x, y, z = mesh.vertices.T.copy()
    dx, dy = np.abs(x) - 1.995, y - .82
    c, s = np.cos(.24), np.sin(.24)
    mesh.vertices = np.column_stack((np.sign(x) * (1.995 + c*dx + s*dy), .82 + c*dy - s*dx, z))


def xm5():
    scene = load("xm5.glb", "12c5b4993526cacd311f371966d1dac26b3758713e082ec04232b4c761265333")
    parts = []
    # The source has the ear pads folded inward. Rotate only the cups
    # about their pivots, keeping the sliders continuous with the headband.
    for node in scene.graph.nodes_geometry:
        transform, key = scene.graph[node]
        if not key.startswith("Mesh"):
            continue
        i = int(key.split("_")[-1]) if "_" in key else 0
        if i not in (3, 4, 5, 6, 7, 24, 25):
            continue
        mesh = scene.geometry[key].copy().apply_transform(transform)
        material = PAD if i in (3, 4, 5, 6) else EDGE if i in (7, 24) else BODY
        mesh.merge_vertices(merge_tex=True, merge_norm=True)
        budget = 3100 if i in (3, 4, 25) else 1750
        mesh = mesh.simplify_quadric_decimation(face_count=budget)
        x, y, z = mesh.vertices.T.copy()
        if i in (3, 4):
            dy, dz = y + .36, np.abs(z) - 1.34
            c, s = np.cos(.50), np.sin(.50)
            y, z = -.36 + c * dy + s * dz, np.sign(z) * (1.34 + c * dz - s * dy)
        mesh.vertices = np.column_stack((z * 1.50, y * 1.36 + 1.41, -x * 1.8 + .012))
        if i in (3, 4):
            tilt_cup(mesh)
        mesh.fix_normals()
        parts.append((mesh, material))
    # Replace the faceted outer shell with a tangent-continuous profile.
    outer = []
    origin = [0.,0.,0.]
    shell(outer,MESH,[(1.43,.001),(1.43,1.05)],origin,.99)
    shell(outer,INK,[(1.418,1.054),(1.441,1.055)],origin,1.0)
    shell(outer,BODY,[(1.435,1.056),(1.45,1.07),(1.51,1.076),(1.645,1.074),
                      (1.67,1.071),(1.68,1.067),(1.684,1.058)],origin,1.,n=64)
    shell(outer,INK,[(1.681,1.059),(1.702,1.059)],origin,1.,n=64)
    shell(outer,BODY,[(1.696,1.056),(1.702,1.068),(1.716,1.072),(1.746,1.07),
                      (1.791,1.057),(1.868,1.013),(1.975,.928),(2.041,.857),
                      (2.082,.794),(2.102,.742),(2.11,.69),(2.112,.54),
                      (2.114,.3),(2.115,.001)],origin,1.,n=64)
    for theta in (.48,1.93,3.6,5.08):
        y,z = np.cos(theta), np.sin(theta)
        for material, off, radius in [(BRASS,1.076,.059),(INK,1.081,.039)]:
            mesh = trimesh.creation.icosphere(subdivisions=2)
            mesh.apply_scale([.037,radius,radius])
            mesh.apply_translation([1.579,off*y,off*z])
            outer.append((mesh,material))
    for mesh, material in both(outer):
        tilt_cup(mesh)
        parts.append((mesh,material))
    # Metallic slider collars.
    for side in (-1,1):
        ring = trimesh.creation.cylinder(radius=.139,height=.043,sections=36)
        ring.apply_transform(trimesh.transformations.rotation_matrix(np.pi/2,[1,0,0]))
        ring.apply_translation([side*1.9,1.414,0])
        parts.append((ring, BRASS))
    pack("xm5", parts)


def surface(rings):
    n = len(rings[0])
    a = np.arange(n * (len(rings) - 1))
    b = np.where(a % n == n - 1, a - n + 1, a + 1)
    faces = np.vstack((np.stack((a, b, b+n), axis=1), np.stack((a, b+n, a+n), axis=1)))
    mesh = trimesh.Trimesh(np.concatenate(rings), faces, process=False)
    # Winding of the swept profile. Flat speaker grilles have no volume.
    if np.dot(mesh.triangles_center[:, 0], mesh.triangles_cross[:, 0]) < 0:
        mesh.invert()
    return mesh


def oval(n, exponent=1.):
    t = np.arange(n) * np.pi * 2 / n
    return [np.sign(f) * np.abs(f) ** exponent for f in (np.cos(t), np.sin(t))]


def shell(parts, material, profile, center, aspect, exponent=1., slant=0., n=32):
    u, v = oval(n, exponent)
    rings = []
    for x, r in profile:
        y, z = u * r, v * aspect * r
        rings.append(np.column_stack((np.full(n, x), y * np.cos(slant) - z * np.sin(slant),
                                      z * np.cos(slant) + y * np.sin(slant))) + center)
    parts.append((surface(rings), material))


def band(parts, material, path, thick, width):
    u, v = oval(12, .68)
    rings = []
    for point, tangent in zip(path, np.gradient(path, axis=0)):
        x, y, z = tangent / np.linalg.norm(tangent)
        rings.append(np.column_stack((u*y*thick, -u*x*thick, v*width)) + point)
    parts.append((surface(rings), material))


def both(parts):
    return parts + [(m.copy().apply_scale([-1, 1, 1]), mat) for m, mat in parts]


def headset(ult):
    # Original profiles for the wide folding band and the ULT's forked yokes.
    parts = []
    t = np.linspace(.0, 1.42, 45)
    arc = np.column_stack((2.12*np.sin(t), 2.44*np.cos(t)+.42, np.full(len(t), -.13)))
    band(parts, PAD, arc[:35], .145, .43 if ult else .37)
    band(parts, BODY, arc[32:], .122, .35 if ult else .3)
    band(parts, BRASS if ult else EDGE, arc[34:36], .132, .36 if ult else .31)
    shell(parts, EDGE, [(-.18,.21), (.085,.21), (.106,.18), (.108,.001)],
          (2.08,.91,-.13), 1.)
    if ult:
        for sign in (-1,1):
            path = np.array([[2.1,.89,-.13], [2.19,.73,sign*.55-.13],
                             [2.2,.45,sign*.88-.13],[2.15,0,sign*.95-.13]])
            band(parts, BODY, path, .093,.108)
    else:
        band(parts, BODY, np.array([[2.1,.92,-.13],[2.17,.65,-.13],[2.18,.38,-.13]]), .102,.27)
    center = [0,0,-.13]
    shell(parts, PAD, [(1.65,.58),(1.39,.62),(1.31,.73),(1.31,.94),(1.42,1.09),
                       (1.58,1.13),(1.74,1.08),(1.78,.91),(1.75,.58)],center,.79,.9,-.16)
    shell(parts, INK, [(1.72,.001),(1.72,1.06),(1.79,1.06)],center,.79,.91,-.16)
    shell(parts, BODY, [(1.78,1.055),(1.84,1.11),(1.99,1.1),(2.09,1.04),(2.175,.88),
                        (2.235,.58),(2.26,.001)],center,.82,.78 if ult else .94,-.16)
    if ult:
        shell(parts, EDGE, [(2.17,.825),(2.215,.808),(2.24,.71),(2.248,.001)],center,.86,.79,-.16)
        shell(parts, LIGHT, [(2.18,.105),(2.228,.092),(2.23,.001)],[0,-.46,.37],1.4)
    else:
        shell(parts, BRASS, [(2.24,.097),(2.27,.097),(2.27,.001)], [0,-.29,.23],1.)
        shell(parts, INK, [(2.272,.076),(2.274,.001)], [0,-.29,.23],1.)
    pack("ult" if ult else "xm6", both(parts))


def earbuds(model):
    parts = []
    center = [1.68,-.055,.048]
    shell(parts, INK, [(-.28,.10),(-.12,.16),(.02,.142)],center,1.)
    if model == "links":
        shell(parts, BODY, [(-.18,.08),(-.1,.2),(.08,.263),(.19,.226),(.23,.12),(.234,.001)],center,.87,.82,-.42)
        shell(parts, MESH, [(0,.068),(.025,.062),(.026,.001)],[1.86,.057,.132],.97)
    elif model == "wf6":
        shell(parts, BODY, [(-.15,.09),(.02,.255),(.165,.31),(.24,.29),(.26,.24),(.265,.001)],center,.68,.72,-.5)
        for d in (-1,1):
            shell(parts, INK, [(0,.044),(.024,.044),(.025,.001)],[1.929,-.055+d*.155,.048-d*.084],.83)
    else:
        shell(parts, INK, [(-.16,.1),(-.065,.22),(.10,.278),(.215,.245),(.23,.214)],center,.89,.93,-.34)
        shell(parts, BODY, [(.22,.225),(.256,.19),(.271,.001)],center,.91,.91,-.35)
        shell(parts, BRASS, [(0,.047),(.038,.045),(.039,.001)],[1.891,.056,.153],1.)
        shell(parts, INK, [(0,.03),(.002,.001)],[1.931,.056,.153],1.)
    # Angle the shells inwards so the driver and the touch surface
    # are both visible in the product view.
    for mesh, _ in parts:
        mesh.apply_translation([-1.68, .055, -.048])
        mesh.apply_transform(trimesh.transformations.rotation_matrix(.64, [0,1,0]))
        mesh.apply_translation([.43, 0, 0])
    pack(model, both(parts))


xm5()
headset(False)
headset(True)
for model in ("wf5", "wf6", "links"):
    earbuds(model)
with (ROOT / "ui/pose-data.js").open("w", encoding="ascii", newline="\n") as out:
    out.write("// Generated by tools/pose_models.py. Credits in THIRD_PARTY_NOTICES.txt.\nconst poseData = {\n")
    for name, encoded in models.items():
        out.write(f"    {name}: '{encoded}',\n")
    out.write("};\n")

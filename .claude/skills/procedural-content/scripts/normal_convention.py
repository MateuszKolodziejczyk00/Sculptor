"""Check and fix the normal map convention: every map is OpenGL, so cross(N, T) * w of a mesh points to -V (the top of the image).
usage: python normal_convention.py check <folder>           GL / DX / unclear for every used normal map, tangent directions of every GLTF
       python normal_convention.py fix-tangents <gltf>      rewrite tangent w in the buffer, so that the bitangent points to -V
       python normal_convention.py flip-green <image.png>   DX -> GL in place, refuses maps that are already GL
The map test needs relief in both U and V: grooves along one axis and UV atlases of models are reported as unclear.
After changing a file, touch the .sptasset files that use it, otherwise the engine keeps the old derived data."""
import collections, glob, json, os, re, sys
from urllib.parse import unquote
import numpy as np
from PIL import Image
from scipy import ndimage

Image.MAX_IMAGE_PIXELS = None
COMPONENTS = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
SIZES = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}

def correlation(path):
	"""A height field's slopes are curl free only in the map's own convention: d(nx/nz)/drow vs d(ny/nz)/dcol, < 0 is GL, > 0 is DX."""
	im = Image.open(path).convert('RGB')
	im = im.crop((0, 0, min(im.width, 2048), min(im.height, 2048)))
	n = np.asarray(im, np.float64)[..., :2] / 255 * 2 - 1
	slopes = n / np.sqrt(np.clip(1 - (n * n).sum(-1, keepdims=True), 0.05, 1))
	u = np.gradient(ndimage.gaussian_filter(slopes[..., 0], 1.5), axis=0)
	v = np.gradient(ndimage.gaussian_filter(slopes[..., 1], 1.5), axis=1)
	d = np.sqrt((u * u).sum() * (v * v).sum())
	return (u * v).sum() / d if d > 1e-9 else 0.0

def convention(c):
	return 'GL' if c < -0.1 else 'DX' if c > 0.1 else 'unclear'

def view(g, bufs, idx):
	"""Accessor as a (count, components) view into the buffer, writable when the buffer is."""
	a = g['accessors'][idx]; v = g['bufferViews'][a['bufferView']]
	t = np.dtype(COMPONENTS[a['componentType']]).newbyteorder('<'); n = SIZES[a['type']]
	return np.ndarray((a['count'], n), t, bufs[v['buffer']], v.get('byteOffset', 0) + a.get('byteOffset', 0),
	                  (v.get('byteStride', t.itemsize * n), t.itemsize))

def load(path, mode):
	g = json.load(open(path, encoding='utf-8'))
	if any('uri' not in b or b['uri'].startswith('data:') for b in g.get('buffers', [])): raise ValueError('embedded buffers are not supported')
	return g, [np.memmap(os.path.join(os.path.dirname(path), unquote(b['uri'])), np.uint8, mode) for b in g.get('buffers', [])]

def tangent_prims(g):
	for m in g.get('meshes', []):
		for p in m['primitives']:
			if {'NORMAL', 'TANGENT', 'TEXCOORD_0'} <= p['attributes'].keys() and 'indices' in p: yield p['attributes'], p['indices']

def uv_gradients(g, bufs, attributes, indices):
	"""Triangles, dP/dU and dP/dV per triangle (not normalized, 0 for degenerate UVs)."""
	P = np.array(view(g, bufs, attributes['POSITION']), np.float64); U = np.array(view(g, bufs, attributes['TEXCOORD_0']), np.float64)
	tris = np.array(view(g, bufs, indices), np.int64).reshape(-1, 3)
	e1, e2 = P[tris[:, 1]] - P[tris[:, 0]], P[tris[:, 2]] - P[tris[:, 0]]
	a, b = U[tris[:, 1]] - U[tris[:, 0]], U[tris[:, 2]] - U[tris[:, 0]]
	area = a[:, 0] * b[:, 1] - b[:, 0] * a[:, 1]
	s = np.where(np.abs(area) > 1e-6 * np.linalg.norm(a, axis=1) * np.linalg.norm(b, axis=1), np.sign(area), 0)[:, None]
	return tris, (e1 * b[:, 1:] - e2 * a[:, 1:]) * s, (e2 * a[:, :1] - e1 * b[:, :1]) * s

def check_gltf(path):
	"""Triangle counts: bitangent to +V, bitangent to -V, tangent against U (fix-tangents can't repair these, the tangent itself is wrong)."""
	g, bufs = load(path, 'r')
	counts = np.zeros(3, int)
	for attributes, indices in tangent_prims(g):
		tris, du, dv = uv_gradients(g, bufs, attributes, indices)
		N, T = (np.array(view(g, bufs, attributes[k]), np.float64)[tris] for k in ('NORMAL', 'TANGENT'))
		B = (np.cross(N, T[..., :3]) * T[..., 3:]).sum(1)
		v = (B * dv).sum(-1)
		counts += (v > 0).sum(), (v < 0).sum(), ((T[..., :3].sum(1) * du).sum(-1) < 0).sum()
	return counts

def fix_tangents(path):
	g, bufs = load(path, 'r+')
	prims = collections.defaultdict(list)   # one vertex buffer can be used by many primitives
	for attributes, indices in tangent_prims(g): prims[attributes['TANGENT']].append((attributes, indices))
	changed = 0
	for tangent, users in prims.items():
		T = view(g, bufs, tangent)
		if T.dtype.kind != 'f': raise ValueError('only float tangents are supported')
		N = np.array(view(g, bufs, users[0][0]['NORMAL']), np.float64)
		dv = np.zeros((len(T), 3))
		for attributes, indices in users:
			tris, _, tri_dv = uv_gradients(g, bufs, attributes, indices)
			for k in range(3): np.add.at(dv, tris[:, k], tri_dv)
		d = (np.cross(N, np.array(T[:, :3], np.float64)) * dv).sum(1)
		w = np.where(d > 0, -1, np.where(d < 0, 1, T[:, 3])).astype(T.dtype)   # no usable UVs: keep
		changed += (w != T[:, 3]).sum()
		T[:, 3] = w
	if changed:
		for b in bufs:
			b.flush()
			os.utime(b.filename)   # writes through a mapping keep the old time on Windows, git would miss the change
	print(f'{path}: {changed} tangents changed')

def flip_green(path):
	if not path.lower().endswith('.png'): sys.exit('only PNG, a JPG would lose quality')
	if convention(c := correlation(path)) == 'GL': sys.exit(f'{path} is already GL ({c:+.2f})')
	im = Image.open(path)   # 16-bit maps end up 8-bit, the engine reads them as 8-bit anyway
	if im.mode not in ('RGB', 'RGBA'): sys.exit(f'{path}: convert {im.mode} to RGB or RGBA first')
	a = np.array(im)
	a[..., 1] = 255 - a[..., 1]
	Image.fromarray(a).save(path)
	print(f'{path}: was {convention(c)} ({c:+.2f}), now {correlation(path):+.2f}')

def gltf_normal_maps(path):
	g = json.load(open(path, encoding='utf-8'))
	for m in g.get('materials', []):
		if 'normalTexture' not in m: continue
		t = g['textures'][m['normalTexture']['index']]
		source = t['source'] if 'source' in t else next(iter(t['extensions'].values()))['source']
		uri = g['images'][source].get('uri', 'data:')
		if not uri.startswith('data:'): yield os.path.normpath(os.path.join(os.path.dirname(path), unquote(uri))), m.get('name', '')

def check(folder):
	users = collections.defaultdict(set)
	for f in glob.glob(os.path.join(folder, '**', '*.sptasset'), recursive=True):
		if os.path.isfile(f):
			for m in re.findall(rb'"NormalsTexPath"\s*:\s*"([^"]+)"', open(f, 'rb').read()):
				users[os.path.normpath(os.path.join(os.path.dirname(f), m.decode()))].add(os.path.basename(f))
	gltfs = sorted(glob.glob(os.path.join(folder, '**', '*.gltf'), recursive=True))
	for f in gltfs:
		for t, name in gltf_normal_maps(f): users[t].add(f'{os.path.basename(f)}:{name}')
	total = collections.Counter()
	for t, u in sorted(users.items()):
		try: c = correlation(t); kind = convention(c)
		except Exception as e: c = 0; kind = f'ERROR {type(e).__name__}'
		total[kind] += 1
		print(f'{kind:8} {c:+.2f} {os.path.relpath(t, folder)}  <- {", ".join(sorted(u)[:3])}{f" +{len(u) - 3}" if len(u) > 3 else ""}')
	print('maps:', dict(total))
	for f in gltfs:
		try: pos, neg, against = check_gltf(f)
		except Exception as e: print(f'ERROR {os.path.relpath(f, folder)}: {e}'); continue
		if pos + neg: print(f'{"+V" if pos > neg else "-V"}  {os.path.relpath(f, folder)}: +V {pos}, -V {neg}{f", tangent against U {against}" if against else ""}')

if __name__ == '__main__':
	commands = {'check': check, 'fix-tangents': fix_tangents, 'flip-green': flip_green}
	if len(sys.argv) != 3 or sys.argv[1] not in commands: sys.exit(__doc__)
	commands[sys.argv[1]](sys.argv[2])

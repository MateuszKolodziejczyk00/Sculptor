"""Generates tileable detail textures for the MaterialsDetail render tests.

Detail blending is neutral at a sampled value of 0.5. Base color is compiled as sRGB, so its 0.5 is stored sRGB-encoded (188); roughness is linear (128).
"""
import os
import numpy as np
from PIL import Image

SIZE = 256
OUT_DIR = os.path.join(os.path.dirname(__file__), '..', 'Textures')


def tileable_noise(rng, size, wavelength):
	# Low-pass filtered white noise in frequency domain, periodic so it tiles
	freq = np.fft.fftfreq(size)
	radius = np.sqrt(freq[:, None] ** 2 + freq[None, :] ** 2)
	spectrum = np.fft.fft2(rng.standard_normal((size, size))) * np.exp(-(radius * wavelength) ** 2)
	noise = np.real(np.fft.ifft2(spectrum))
	return (noise - noise.mean()) / noise.std()


def linear_to_srgb(x):
	return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def save(name, data):
	Image.fromarray(np.clip(np.round(data * 255.0), 0, 255).astype(np.uint8)).save(os.path.join(OUT_DIR, name))


def main():
	rng = np.random.default_rng(1234)

	height = tileable_noise(rng, SIZE, 12.0) * 0.6 + tileable_noise(rng, SIZE, 3.0) * 0.4
	grain  = tileable_noise(rng, SIZE, 2.0)

	color = np.clip(0.5 + 0.12 * height + 0.05 * grain, 0.0, 1.0)
	save('Detail_BaseColor.png', np.repeat(linear_to_srgb(color)[:, :, None], 3, axis=2))

	roughness = np.clip(0.5 + 0.1 * grain, 0.0, 1.0)
	save('Detail_Roughness.png', np.repeat(roughness[:, :, None], 3, axis=2))

	strength = 0.04
	dx = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) * 0.5
	dy = (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) * 0.5
	normal = np.stack([-dx * strength * SIZE / 16.0, dy * strength * SIZE / 16.0, np.ones_like(height)], axis=2)
	normal /= np.linalg.norm(normal, axis=2, keepdims=True)
	save('Detail_Normal.png', normal * 0.5 + 0.5)


if __name__ == '__main__':
	main()

#ifndef SHADING_HLSLI
#define SHADING_HLSLI

#include "Shading/BRDFs/Diffuse.hlsli"
#include "Shading/BRDFs/Specular.hlsli"

typealias DiffuseBRDF   = EONDiffuseBRDF;
typealias SpecularBRDF  = GGXSpecularBRDF<true, true>;
typealias ClearCoatBRDF = GGXClearCoatBRDF<true>;


struct LightingContribution
{
	static LightingContribution Create(in float3 inSceneLuminance, in float3 inEyeAdaptationLuminance)
	{
		LightingContribution res;
		res.sceneLuminance         = inSceneLuminance;
		res.eyeAdaptationLuminance = inEyeAdaptationLuminance;
		return res;
	}

	static LightingContribution Create(in float3 inLuminance)
	{
		return Create(inLuminance, inLuminance);
	}

	float3 sceneLuminance;
	float3 eyeAdaptationLuminance;
};


LightingContribution operator*(LightingContribution lhs, float rhs)
{
	LightingContribution res;
	res.sceneLuminance         = lhs.sceneLuminance * rhs;
	res.eyeAdaptationLuminance = lhs.eyeAdaptationLuminance * rhs;
	return res;
}


LightingContribution operator*(LightingContribution lhs, float3 rhs)
{
	LightingContribution res;
	res.sceneLuminance         = lhs.sceneLuminance * rhs;
	res.eyeAdaptationLuminance = lhs.eyeAdaptationLuminance * rhs;
	return res;
}


struct BRDFLobes
{
	float3 diffuse;
	float3 specular;
};


interface ILightShape
{
	float3 GetLightDir();

	LobeVectors ComputeSpecularLobeVectors(in ShadedSurface surface, in SurfaceVectors surfaceVectors);

	float ComputeSpecularNormalization(in float alpha);
};


struct PunctualLightShape : ILightShape
{
	float3 lightDir;

	float3 GetLightDir()
	{
		return lightDir;
	}

	LobeVectors ComputeSpecularLobeVectors(in ShadedSurface surface, in SurfaceVectors surfaceVectors)
	{
		return LobeVectors(surface, surfaceVectors, lightDir);
	}

	float ComputeSpecularNormalization(in float alpha)
	{
		return 1.f;
	}
};


// Based on "Real Shading in Unreal Engine 4" by Brian Karis, sphere lights representative point and energy normalization
struct DiskLightShape : ILightShape
{
	float3 lightDir;
	float  diskCos;
	float  diskSin;

	float3 GetLightDir()
	{
		return lightDir;
	}

	LobeVectors ComputeSpecularLobeVectors(in ShadedSurface surface, in SurfaceVectors surfaceVectors)
	{
		const float3 reflectionDir = reflect(-surfaceVectors.viewDir, surface.normal);

		const float LoR = dot(lightDir, reflectionDir);

		float3 specularLightDir = reflectionDir;
		if (LoR < diskCos)
		{
			const float3 centerToRay = reflectionDir - LoR * lightDir;
			specularLightDir = diskCos * lightDir + diskSin * normalize(centerToRay);
		}

		return LobeVectors(surface, surfaceVectors, specularLightDir);
	}

	float ComputeSpecularNormalization(in float alpha)
	{
		return Pow2(alpha / saturate(alpha + diskSin / 3.f));
	}
};


interface IClosure
{
	static BRDFLobes Evaluate<let allowDeltaBRDF : bool, TLightShape : ILightShape>(in ShadedSurface surface, in float3 viewDir, in TLightShape lightShape);

	static BRDFLobes Evaluate<let allowDeltaBRDF : bool>(in ShadedSurface surface, in float3 viewDir, in float3 lightDir)
	{
		const PunctualLightShape lightShape = { lightDir };
		return Evaluate<allowDeltaBRDF, PunctualLightShape>(surface, viewDir, lightShape);
	}

	static LightingContribution EvaluateContribution<let allowDeltaBRDF : bool>(in ShadedSurface surface, in float3 viewDir, in float3 lightDir, in float3 peakIlluminance)
	{
		const PunctualLightShape lightShape = { lightDir };
		return EvaluateContribution<allowDeltaBRDF, PunctualLightShape>(surface, viewDir, lightShape, peakIlluminance);
	}

	static LightingContribution EvaluateContribution<let allowDeltaBRDF : bool, TLightShape : ILightShape>(in ShadedSurface surface, in float3 viewDir, in TLightShape lightShape, in float3 peakIlluminance)
	{
		const BRDFLobes brdf = Evaluate<allowDeltaBRDF, TLightShape>(surface, viewDir, lightShape);

		const float3 sceneLuminance         = (brdf.diffuse + brdf.specular) * peakIlluminance;
		const float3 eyeAdaptationLuminance = brdf_utils::lambert::Evaluate(1.f) * peakIlluminance;

		return LightingContribution::Create(sceneLuminance, eyeAdaptationLuminance);
	}

	static BRDFLobes RTEvaluate(in ShadedSurface surface, in float3 viewDir, in float3 lightDir)
	{
		return Evaluate<true>(surface, viewDir, lightDir);
	}

	static ShadingSample Sample(in ShadedSurface surface, in float3 viewDir, inout RngState rng);
};


struct OpaqueClosure : IClosure
{
	static float RoughnessDeltaThreshold = 0.01f;
	static float RoughnessNoResamplingThreshold = 0.1f;

	static float minRoughness = 0.045f;

	static BRDFLobes Evaluate<let allowDeltaBRDF : bool, TLightShape : ILightShape>(in ShadedSurface surface, in float3 viewDir, in TLightShape lightShape)
	{
		const bool isDelta = allowDeltaBRDF && surface.roughness < RoughnessDeltaThreshold;

		surface.roughness          = max(surface.roughness, minRoughness);
		surface.clearCoatRoughness = max(surface.clearCoatRoughness, minRoughness);

		const SurfaceVectors surfaceVectors  = SurfaceVectors(surface, viewDir);
		const LobeVectors    diffuseVectors  = LobeVectors(surface, surfaceVectors, lightShape.GetLightDir());
		const LobeVectors    specularVectors = lightShape.ComputeSpecularLobeVectors(surface, surfaceVectors);

		if (isDelta)
		{
			const float3 f = brdf_utils::F_Schlick(surface.f0, specularVectors.VoH);

			BRDFLobes lobes;
			lobes.specular = f;
			lobes.diffuse  = DiffuseBRDF::Evaluate(surface, surfaceVectors, diffuseVectors) * (1.f - f) * diffuseVectors.NoL;
			return lobes;
		}
		else
		{
			const float clearCoatNormalization = lightShape.ComputeSpecularNormalization(RoughnessToAlpha(surface.clearCoatRoughness));
			const float3 clearCoat = ClearCoatBRDF::Evaluate(surface, surfaceVectors, specularVectors) * surface.clearCoatWeight * clearCoatNormalization;

			float3 clearCoatThroughput  = lerp(1.f, ClearCoatBRDF::ComputeThroughput(surface, surfaceVectors.NoV, specularVectors.NoL), surface.clearCoatWeight);

			if (surface.clearCoatWeight > 0.f)
			{
				const float3 darkening = lerp(1.f, ClearCoatBRDF::ComputeDarkeningFactor(surface, surfaceVectors), surface.clearCoatWeight);
				clearCoatThroughput *= darkening;
			}

			const float specularNormalization = lightShape.ComputeSpecularNormalization(RoughnessToAlpha(surface.roughness));

			float3 specularThroughput;
			const float3 specular = SpecularBRDF::Evaluate(surface, surfaceVectors, specularVectors, OUT specularThroughput) * clearCoatThroughput * specularNormalization;
			const float3 diffuse = DiffuseBRDF::Evaluate(surface, surfaceVectors, diffuseVectors) * specularThroughput * clearCoatThroughput;

			BRDFLobes lobes;
			lobes.diffuse = diffuse * diffuseVectors.NoL;
			lobes.specular = (specular + clearCoat) * specularVectors.NoL;

			return lobes;
		}
	}

	static ShadingSample Sample(in ShadedSurface surface, in float3 viewDir, inout RngState rng)
	{
		// Roughness below RoughnessDeltaThreshold isn't clamped, it's sampled as delta lobe
		surface.roughness          = surface.roughness < RoughnessDeltaThreshold ? surface.roughness : max(surface.roughness, minRoughness);
		surface.clearCoatRoughness = max(surface.clearCoatRoughness, minRoughness);

		float3 direction;

		const float NoV = dot(surface.normal, viewDir);

		const LobeProbabilities lobeProbabilites = EstimateLobeProbabilities(surface, NoV);

		const float lobeRng = rng.Next();

		bool isDiffuse = false, isSpecular = false, isClearCoat = false;
		if (lobeRng < lobeProbabilites.diffuse)
		{
			isDiffuse = true;
		}
		else if (lobeRng < lobeProbabilites.diffuse + lobeProbabilites.specular)
		{
			isSpecular = true;
		}
		else
		{
			isClearCoat = true;
		}

		float diffusePdf  = 0.f;
		float specularPdf = 0.f;
		float clearCoatPdf = 0.f;

		const float alpha = RoughnessToAlpha(surface.roughness);

		if(isDiffuse)
		{
			const float2 noise = float2(rng.Next(), rng.Next());

			const ShadingSample sample = DiffuseBRDF::Sample(surface.normal, surface.roughness, viewDir, noise);
			direction  = sample.direction;
			diffusePdf = sample.pdf;

			specularPdf  = lobeProbabilites.specular   > 0.f ? SpecularBRDF::PDF(surface.normal, surface.roughness, viewDir, direction) : 0.f;
			clearCoatPdf = lobeProbabilites.clearCoat > 0.f ? ClearCoatBRDF::PDF(surface.normal, surface.clearCoatRoughness, viewDir, direction) : 0.f;
		}
		else if(isSpecular)
		{
			if (surface.roughness < RoughnessDeltaThreshold)
			{
				direction = reflect(-viewDir, surface.normal);
				specularPdf  = -1.f; // -1 means specular trace
				diffusePdf   = 0.f;
				clearCoatPdf = 0.f;
			}
			else
			{
				const float2 noise = float2(rng.Next(), rng.Next());

				const ShadingSample sample = SpecularBRDF::Sample(surface.normal, surface.roughness, viewDir, noise);

				direction    = sample.direction;
				specularPdf  = sample.pdf;
				diffusePdf   = DiffuseBRDF::PDF(surface.normal, surface.roughness, viewDir, direction);
				clearCoatPdf = ClearCoatBRDF::PDF(surface.normal, surface.clearCoatRoughness, viewDir, direction);
			}
		}
		else if(isClearCoat)
		{
			const float2 noise = float2(rng.Next(), rng.Next());

			const ShadingSample sample = ClearCoatBRDF::Sample(surface.normal, surface.clearCoatRoughness, viewDir, noise);

			direction = sample.direction;
			clearCoatPdf = sample.pdf;

			diffusePdf = DiffuseBRDF::PDF(surface.normal, surface.roughness, viewDir, direction);
			specularPdf = SpecularBRDF::PDF(surface.normal, surface.roughness, viewDir, direction);
		}

		// Apply the balance heuristic
		const float finalPDF = diffusePdf * lobeProbabilites.diffuse + specularPdf * lobeProbabilites.specular + clearCoatPdf * lobeProbabilites.clearCoat;

		ShadingSample result;
		result.direction = direction;
		result.pdf       = finalPDF;

		return result;
	}

	// Solid angle pdf of Sample() for given direction
	static float PDF(in ShadedSurface surface, in float3 viewDir, in float3 direction)
	{
		SPT_CHECK_MSG(surface.roughness >= RoughnessDeltaThreshold, L"OpaqueClosure::PDF: delta lobe has no pdf (roughness: {})", surface.roughness);

		surface.roughness          = max(surface.roughness, minRoughness);
		surface.clearCoatRoughness = max(surface.clearCoatRoughness, minRoughness);

		const LobeProbabilities lobeProbabilites = EstimateLobeProbabilities(surface, dot(surface.normal, viewDir));

		const float diffusePdf   = lobeProbabilites.diffuse   > 0.f ? DiffuseBRDF::PDF(surface.normal, surface.roughness, viewDir, direction) : 0.f;
		const float specularPdf  = lobeProbabilites.specular  > 0.f ? SpecularBRDF::PDF(surface.normal, surface.roughness, viewDir, direction) : 0.f;
		const float clearCoatPdf = lobeProbabilites.clearCoat > 0.f ? ClearCoatBRDF::PDF(surface.normal, surface.clearCoatRoughness, viewDir, direction) : 0.f;

		return diffusePdf * lobeProbabilites.diffuse + specularPdf * lobeProbabilites.specular + clearCoatPdf * lobeProbabilites.clearCoat;
	}

	static LobeProbabilities EstimateLobeProbabilities(in ShadedSurface surface, in float NdotV)
	{
		if (NdotV <= 0.f)
		{
			LobeProbabilities res;
			res.diffuse = 1.f;
			res.specular = 0.f;
			res.clearCoat = 0.f;

			return res;
		}

		if (surface.roughness < RoughnessDeltaThreshold)
		{
			LobeProbabilities res;
			res.diffuse = 0.f;
			res.specular = 1.f;
			res.clearCoat = 0.f;
	
			return res;
		}
	
		const float3 envBRDF = EnvBRDFApprox(surface.f0, RoughnessToAlpha(surface.roughness), NdotV);
		const float3 clearCoatEnvBRDF = EnvBRDFApprox(brdf_utils::clearCoatF0, RoughnessToAlpha(surface.clearCoatRoughness), NdotV) * surface.clearCoatWeight;
	
		const float3 clearCoatThroughput = 1.f - clearCoatEnvBRDF;
		const float3 specularThroughput = (1.f - envBRDF);
	
		//const float clearCoatLum = Luminance(clearCoatEnvBRDF);
		//const float specLum = Luminance(envBRDF * clearCoatThroughput);
		//const float diffLum = Luminance(surface.albedo * specularThroughput * clearCoatThroughput);
		//const float totalLum = specLum + diffLum + clearCoatLum;

		const float clearCoatLum = Luminance(clearCoatEnvBRDF) * (1.f + 4.f * Pow2(1.f - surface.clearCoatRoughness));
		const float specLum      = Luminance(envBRDF * clearCoatThroughput) * (1.f + 4.f * Pow2(1.f - surface.roughness));
		const float diffLum      = Luminance(surface.albedo * specularThroughput * clearCoatThroughput);
		const float totalLum = specLum + diffLum + clearCoatLum;

		//const float diffuseProbability = diffLum > 0.f ? clamp(diffLum / totalLum, 0.05f, 0.9f) : 0.f;
	
		if (totalLum <= 0.f)
		{
			LobeProbabilities res;
			res.diffuse = 1.f;
			res.specular = 0.f;
			res.clearCoat = 0.f;
	
			return res;
		}
	
		const float diffuseProbability   = clamp(diffLum / totalLum, 0.05f, 0.9f);
		const float clearCoatProbability = surface.clearCoatWeight > 0.f ? clamp(clearCoatLum / totalLum, 0.05f, 0.9f) : 0.f;
		const float specularProbability  = 1.f - diffuseProbability - clearCoatProbability;
	
		LobeProbabilities res;
		res.diffuse   = diffuseProbability;
		res.specular  = specularProbability;
		res.clearCoat = clearCoatProbability;
	
		return res;
	}
};


LightingContribution DoShading(in ShadedSurface surface, in float3 lightDir, in float3 viewDir, in float3 peakIlluminance)
{
	return OpaqueClosure::EvaluateContribution<false>(surface, lightDir, viewDir, peakIlluminance);
}

typealias RTClosure = OpaqueClosure;

#endif // SHADING_HLSLI

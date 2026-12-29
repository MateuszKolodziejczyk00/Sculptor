StartProjectsType(EProjectType.Engine)

SetProjectsSubgroupName("Core")
IncludeProject("SculptorCore")
IncludeProject("Math")
IncludeProject("ProfilerCore")
IncludeProject("Platform")
IncludeProject("SculptorLib")
IncludeProject("SculptorLibTests")
IncludeProject("Tokenizer")

SetProjectsSubgroupName("Serialization")
IncludeProjectFromDirectory("Serialization/Serialization", "Serialization")
IncludeProjectFromDirectory("Serialization/SerializationTests", "SerializationTests")

SetProjectsSubgroupName("Core/Utils/Blackboard")
IncludeProject("Blackboard")
IncludeProject("BlackboardTests")

SetProjectsSubgroupName("Core/JobSystem")
IncludeProject("JobSystem")
IncludeProject("JobSystemTests")

SetProjectsSubgroupName("Core/AssetSystem")
IncludeProjectFromDirectory("Assets/DDC", "DDC")
IncludeProjectFromDirectory("Assets/AssetsSystem", "AssetsSystem")

SetProjectsSubgroupName("Engine")
IncludeProject("RTTI")
IncludeProject("EngineCore")
IncludeProject("Input")

SetProjectsSubgroupName("Core/ECS")
IncludeProject("SculptorECS")

SetProjectsSubgroupName("UI")
IncludeProject("UICore")
IncludeProject("ScUI")
IncludeProject("PropertiesPanel")

SetProjectsSubgroupName("Graphics/RHI")
IncludeProject("RHI")

SetProjectsSubgroupName("Graphics/Platform")
IncludeProject("PlatformWindow")

SetProjectsSubgroupName("Graphics/Rendering")
IncludeProject("ShaderStructs")

SetProjectsSubgroupName("Graphics/Shaders")
IncludeProject("ShaderMetaData")
IncludeProject("ShaderCompiler")

SetProjectsSubgroupName("Graphics/Rendering")
IncludeProject("RendererCore")
IncludeProject("RenderGraph")

SetProjectsSubgroupName("SDD")
IncludeProject("SDDTests")

SetProjectsSubgroupName("Graphics/Rendering/DLSS")
IncludeProjectFromDirectory("DLSS/SculptorDLSSVulkan", "SculptorDLSSVulkan")
IncludeProjectFromDirectory("DLSS/SculptorDLSS", "SculptorDLSS")

SetProjectsSubgroupName("Graphics/Rendering")
IncludeProject("Graphics")
IncludeProject("Materials")

SetProjectsSubgroupName("Scene")
IncludeProject("RenderScene")
IncludeProject("SceneRenderer")

SetProjectsSubgroupName("Core/AssetSystem")
IncludeProjectFromDirectory("Assets/AssetsSystemTests",    "AssetsSystemTests")
IncludeProjectFromDirectory("Assets/TextureAsset",         "TextureAsset")
IncludeProjectFromDirectory("Assets/TextureAssetTests",    "TextureAssetTests")
IncludeProjectFromDirectory("Assets/IESProfileAsset",      "IESProfileAsset")
IncludeProjectFromDirectory("Assets/IESProfileAssetTests", "IESProfileAssetTests")
IncludeProjectFromDirectory("Assets/MaterialAsset",        "MaterialAsset")
IncludeProjectFromDirectory("Assets/MaterialAssetTests",   "MaterialAssetTests")
IncludeProjectFromDirectory("Assets/TerrainAsset",         "TerrainAsset")
IncludeProjectFromDirectory("Assets/TerrainAssetTests",    "TerrainAssetTests")
IncludeProjectFromDirectory("Assets/CloudscapeAsset",      "CloudscapeAsset")
IncludeProjectFromDirectory("Assets/MeshAsset",            "MeshAsset")
IncludeProjectFromDirectory("Assets/MeshAssetTests",       "MeshAssetTests")
IncludeProjectFromDirectory("Assets/PrefabAsset",          "PrefabAsset")
IncludeProjectFromDirectory("Assets/SceneAsset",           "SceneAsset")
IncludeProjectFromDirectory("Assets/Assets",               "Assets")

SetProjectsSubgroupName("Engine")
IncludeProject("GameFramework")

SetProjectsSubgroupName("Tools")
IncludeProject("Profiler")
IncludeProject("RenderGraphCapturer")
IncludeProject("RenderSceneTools")

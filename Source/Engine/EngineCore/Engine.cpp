#include "Engine.h"
#include "Paths.h"
#include "MemoryTracker.h"
#include "JobSystem.h"
#include "RTTI.h"

namespace spt::engn
{

Engine* g_engineInstance = nullptr;

Engine& Engine::Get()
{
	SPT_CHECK(g_engineInstance != nullptr);
	return *g_engineInstance;
}

void Engine::Initialize(const EngineInitializationParams& initializationParams)
{
	SPT_PROFILER_FUNCTION();

	lib::HashedStringDB::Initialize();

	SPT_CHECK(g_engineInstance == nullptr);
	g_engineInstance = new Engine();

#if SPT_ENABLE_MEMORY_TRACKING
	MemoryTracker::RegisterModule(lib::GetMemoryArenasRegistry());
	MemoryTracker::RegisterModule(js::GetMemoryArenasRegistry());
	MemoryTracker::RegisterModule(rtti::GetMemoryArenasRegistry());
#endif // SPT_ENABLE_MEMORY_TRACKING

	platf::CmdLineArgs cmdLineArgs = platf::Platform::GetCommandLineArguments();
	cmdLineArgs.insert(cmdLineArgs.end(), initializationParams.additionalArgs.cbegin(), initializationParams.additionalArgs.cend());

	g_engineInstance->m_cmdLineArgs.Parse(cmdLineArgs);

	if (g_engineInstance->m_cmdLineArgs.Contains("-FixedDeltaTime"))
	{
		g_engineInstance->m_timer.SetFixedDeltaTime(std::stof(g_engineInstance->m_cmdLineArgs.GetValue("-FixedDeltaTime").ToString()));
	}

	g_engineInstance->m_paths.Initialize(g_engineInstance->m_cmdLineArgs);

	g_engineInstance->m_modulesManager.Initialize();

	g_engineInstance->GetPluginsManager().InitializePlugins(PluginFactoriesRegistry::GetInstance().GetFactories());
}

void Engine::InitializeModule(Engine& engineInstance)
{
	SPT_PROFILER_FUNCTION();

	SPT_CHECK(g_engineInstance == nullptr);
	g_engineInstance = &engineInstance;

#if SPT_ENABLE_MEMORY_TRACKING
	MemoryTracker::RegisterModule(lib::GetMemoryArenasRegistry());
#endif // SPT_ENABLE_MEMORY_TRACKING

	g_engineInstance->GetPluginsManager().InitializePlugins(PluginFactoriesRegistry::GetInstance().GetFactories());
}

Real32 Engine::BeginFrame()
{
	SPT_PROFILER_FUNCTION();

	const float deltaTime = m_timer.Tick();
	m_onBeginFrameDelegate.Broadcast();

	return deltaTime;
}

void Engine::ResetTimer()
{
	m_timer.Reset();
}

Engine::OnBeginFrameDelegate& Engine::GetOnBeginFrameDelegate()
{
	return m_onBeginFrameDelegate;
}

const CommandLineArguments& Engine::GetCmdLineArgs()
{
	return m_cmdLineArgs;
}

const EngineTimer& Engine::GetEngineTimer() const
{
	return m_timer;
}

Real32 Engine::GetTime() const
{
	return m_timer.GetTime();
}

Engine& GetEngine()
{
	return Engine::Get();
}

const EngineTimer& GetEngineTimer()
{
	return Engine::Get().GetEngineTimer();
}

} // spt::engn

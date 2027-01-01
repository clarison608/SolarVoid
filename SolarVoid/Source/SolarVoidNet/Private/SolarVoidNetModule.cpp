#include "Modules/ModuleManager.h"
#include "SolarVoidNetLog.h"
#include "SVWorldService.h"

DEFINE_LOG_CATEGORY(LogSolarVoidNet);

class FSolarVoidNetModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		// M7.3: before any world loads, so zones, life, buildings, loot and vehicles read their saves from the world service.
		FSVWorldService::StartIfConfigured();
	}

	virtual void ShutdownModule() override
	{
		// After the world is torn down (its subsystems' last saves are queued by then): store them and release the locks.
		FSVWorldService::Stop();
	}
};

IMPLEMENT_MODULE(FSolarVoidNetModule, SolarVoidNet);

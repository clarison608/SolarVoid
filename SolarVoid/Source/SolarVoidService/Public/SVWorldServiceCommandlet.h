#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "SVWorldServiceCommandlet.generated.h"

SOLARVOIDSERVICE_API DECLARE_LOG_CATEGORY_EXTERN(LogSolarVoidService, Log, All);

/**
 * M7.3 world service: UnrealEditor-Cmd.exe SolarVoid.uproject -run=SVWorldService [-SVWorldDb=<file>] [-SVWorldPort=<port>]
 *
 * Owns one SQLite database and answers game servers over HTTP on localhost (server.json world_service.port). Runs until
 * POST /v1/shutdown or the process is asked to exit. API (query parameters; document bodies are raw JSON text):
 *   GET  /v1/status
 *   GET  /v1/doc?scope=&key=                              200 body, header X-SV-Revision | 404
 *   PUT  /v1/doc?scope=&key=&server=[&base=][&lock=]      200 {"revision"} | 409 {"reason":"locked"|"stale","holder","revision"}
 *   POST /v1/lock?name=&server=                           200 {"holder","until_s"} | 409 {"holder","seconds_left"}
 *   POST /v1/unlock?name=&server=                         200
 *   POST /v1/renew?server=   body {"names":[...]}         200 {"lost":[...]}
 *   POST /v1/shutdown                                     200, then the service stops
 */
UCLASS()
class SOLARVOIDSERVICE_API USVWorldServiceCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	USVWorldServiceCommandlet();
	virtual int32 Main(const FString& Params) override;
};

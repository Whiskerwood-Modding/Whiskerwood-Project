// Builds the round-trip test assets (blueprints, enums, structs) from JSON specs written by RoundTrip/Authoring/rtgen.py

#pragma once

#include "Commandlets/Commandlet.h"
#include "BPRoundTripAuthorCommandlet.generated.h"

UCLASS()
class UBPRoundTripAuthorCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UBPRoundTripAuthorCommandlet();

	// -Specs=<dir of *.json> [-Only=<asset name>]
	virtual int32 Main(const FString& Params) override;
};

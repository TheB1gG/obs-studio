#include "MultitrackVideoError.hpp"

MultitrackVideoError MultitrackVideoError::critical(QString error)
{
	return {Type::Critical, error};
}

MultitrackVideoError MultitrackVideoError::warning(QString error)
{
	return {Type::Warning, error};
}

MultitrackVideoError MultitrackVideoError::cancel()
{
	return {Type::Cancel, {}};
}

/* ShowDialog was removed on 2026-12-17 with the plain-settings fallback it offered ("do you want to retry
 * using single encode settings?"). It had had no caller since the 2026-11-22 refusal incident was answered
 * by refusing the destination and speaking the refusal (AGENTS 9.11): the start path never interrupts the
 * user for a fetch that libobs will not proceed without (E6a, no modal during Start), the card carries the
 * reason, and the provider's own warning dialog stays where it has a parent and a stream about to start
 * that the user can still cancel (HandleGoLiveApiErrors, GoLiveAPI_Network.cpp). What survives here is the
 * value the surfaces read, not a prompt. */

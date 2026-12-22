#include "Cli/AutomationCommands.h"
#include "Cli/CommandDispatcher.h"

#include "Gambit/Core/Log.h"
#include "Gambit/Core/PlatformDetection.h"

#if defined(GB_PLATFORM_WINDOWS)
#	include <fcntl.h>
#	include <io.h>

#	include <cstdio>
#endif

#include <exception>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
	using namespace Gambit;

#if defined(GB_PLATFORM_WINDOWS)
	// The C runtime would write "\r\n" for every "\n": results and the protocol are the same bytes on every platform.
	// A failure leaves the stream in text mode, which only affects the line endings.
	(void)_setmode(_fileno(stdout), _O_BINARY);
	(void)_setmode(_fileno(stderr), _O_BINARY);
#endif

	// stdout carries command results (and, for `gambit mcp`, the protocol), so diagnostics go to stderr.
	LogConfig logConfig;
	logConfig.Level = LogLevel::Warn;
	logConfig.ConsoleTarget = ConsoleStream::StdErr;
	logConfig.RingBufferCapacity = 2048; // log.read in a batch
	Log::Init(logConfig);

	Cli::CommandDispatcher dispatcher("gambit");
	Cli::RegisterBuiltinCommands(dispatcher);
	Cli::RegisterAutomationCommands(dispatcher);

	int exitCode = Cli::ExitFailure;
	try
	{
		// argc can be 0 when a process is spawned without arguments, not even its own name.
		const std::vector<std::string> args =
			argc > 1 ? std::vector<std::string>(argv + 1, argv + argc) : std::vector<std::string>();
		exitCode = dispatcher.Run(args, Cli::CommandContext{ std::cout, std::cerr });
	}
	catch (const std::exception& exception)
	{
		GB_CRITICAL("unhandled exception: {}", exception.what());
	}

	Log::Shutdown();
	return exitCode;
}

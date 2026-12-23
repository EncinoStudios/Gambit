#include <doctest/doctest.h>

#include "Gambit/Core/Utf8.h"
#include "Gambit/Scripting/LuaTestReport.h"

#include <format>
#include <string>
#include <string_view>
#include <vector>

// The reports of a test run (D-095): the JUnit XML stays well-formed whatever tests are named and say.

using namespace Gambit;

namespace
{
	// Enough of an XML parser for what the writer produces: tags nest, attribute values are quoted and hold no '<',
	// '&' starts a known reference and only XML characters occur.
	bool IsWellFormed(std::string_view xml)
	{
		if (!IsValidUtf8(xml))
		{
			return false;
		}
		for (const char character : xml)
		{
			const auto byte = static_cast<unsigned char>(character);
			if (byte < 0x20 && byte != '\n' && byte != '\t' && byte != '\r')
			{
				return false;
			}
		}
		// U+FFFE and U+FFFF are valid UTF-8 but not XML characters.
		if (xml.find("\xEF\xBF\xBE") != std::string_view::npos || xml.find("\xEF\xBF\xBF") != std::string_view::npos)
		{
			return false;
		}
		const auto reference = [&](size_t at) {
			for (const std::string_view known :
			     { "&amp;", "&lt;", "&gt;", "&quot;", "&apos;", "&#9;", "&#10;", "&#13;" })
			{
				if (xml.substr(at).starts_with(known))
				{
					return true;
				}
			}
			return false;
		};
		std::vector<std::string_view> open;
		size_t index = xml.starts_with("<?xml") ? xml.find("?>") + 2 : 0;
		while (index < xml.size())
		{
			if (xml[index] == '&' && !reference(index))
			{
				return false;
			}
			if (xml[index] != '<')
			{
				++index;
				continue;
			}
			const bool closing = index + 1 < xml.size() && xml[index + 1] == '/';
			size_t at = index + (closing ? 2 : 1);
			const size_t start = at;
			while (at < xml.size() && xml[at] != ' ' && xml[at] != '>' && xml[at] != '/')
			{
				++at;
			}
			const std::string_view name = xml.substr(start, at - start);
			char quote = 0;
			for (; at < xml.size() && (quote != 0 || xml[at] != '>'); ++at)
			{
				if (quote != 0)
				{
					if (xml[at] == '<' || (xml[at] == '&' && !reference(at)))
					{
						return false;
					}
					quote = xml[at] == quote ? 0 : quote;
				}
				else if (xml[at] == '"')
				{
					quote = '"';
				}
			}
			if (at >= xml.size() || name.empty())
			{
				return false;
			}
			if (closing)
			{
				if (open.empty() || open.back() != name)
				{
					return false;
				}
				open.pop_back();
			}
			else if (xml[at - 1] != '/')
			{
				open.push_back(name);
			}
			index = at + 1;
		}
		return open.empty();
	}

	std::string Hostile()
	{
		std::string text = "a<b>&c \"d\" 'e' ]]> \n\t\r";
		for (int code = 0; code < 0x20; ++code)
		{
			text += static_cast<char>(code);
		}
		text += "\x7F \xFF\xFE\xC0\xAF \xED\xA0\x80 \xEF\xBF\xBF \xF4\x90\x80\x80 \xE2\x82 \xE2\x82\xAC";
		return text;
	}

	LuaTestReport HostileReport()
	{
		LuaTestReport report;
		report.Project = Hostile();
		for (const LuaTestStatus status :
		     { LuaTestStatus::Passed, LuaTestStatus::Failed, LuaTestStatus::Error, LuaTestStatus::Skipped })
		{
			LuaTestResult test;
			test.Name = Hostile();
			test.File = Hostile();
			test.Status = status;
			test.SkipReason = Hostile();
			if (status == LuaTestStatus::Failed || status == LuaTestStatus::Error)
			{
				LuaTestMessage message;
				message.IsError = status == LuaTestStatus::Error;
				message.File = Hostile();
				message.Line = 3;
				message.Message = Hostile();
				message.Traceback = Hostile();
				test.Messages = { message, message };
				test.Log = { Hostile(), "" };
			}
			report.Tests.push_back(std::move(test));
		}
		return report;
	}
}

TEST_CASE("Scripting: the JUnit XML stays well-formed for any name and message")
{
	CHECK(IsWellFormed("<a x=\"1\"><b/>&amp;</a>"));
	CHECK_FALSE(IsWellFormed("<a><b></a></b>"));
	CHECK_FALSE(IsWellFormed("<a>&nope;</a>"));
	CHECK_FALSE(IsWellFormed("<a x=\"<\"></a>"));

	const std::string xml = ToJUnitXml(HostileReport());
	CHECK(IsWellFormed(xml));
	CHECK(xml.find("tests=\"4\" failures=\"1\" errors=\"1\" skipped=\"1\"") != std::string::npos);
	CHECK(xml.find("\xE2\x82\xAC") != std::string::npos); // valid text is kept

	// The JSON form and the summary take the same text.
	CHECK_NOTHROW(static_cast<void>(ToJson(HostileReport()).dump()));
	CHECK(IsValidUtf8(FormatSummary(HostileReport())));
}

TEST_CASE("Scripting: the JUnit XML groups tests by a dotted class name and keeps their file and line")
{
	LuaTestReport report;
	report.Project = "Game";
	LuaTestResult test;
	test.Name = "opens";
	test.File = "Tests/Doors/v1.2 Open.lua";
	test.Line = 7;
	report.Tests.push_back(test);
	const std::string xml = ToJUnitXml(report);
	CHECK(xml.find("name=\"opens\" classname=\"Tests.Doors.v1_2 Open\"") != std::string::npos);
	CHECK(xml.find("file=\"Tests/Doors/v1.2 Open.lua\" line=\"7\"") != std::string::npos);
}

TEST_CASE("Scripting: the summary stays short whatever a test writes, and never hides an error")
{
	LuaTestReport report;
	LuaTestResult test;
	test.Name = "noisy";
	test.File = "Tests/A.lua";
	test.Status = LuaTestStatus::Error;
	for (int index = 0; index < 50; ++index)
	{
		LuaTestMessage message;
		message.Message = std::string(599, 'x') + "\xE2\x82\xAC" + std::string(2000, 'x');
		message.IsError = index == 49;
		test.Messages.push_back(message);
		test.Log.push_back(std::format("line {}", index));
	}
	test.DroppedMessages = 5;
	report.Tests.push_back(test);

	const std::string summary = FormatSummary(report);
	CHECK(summary.size() < 10'000);
	CHECK(IsValidUtf8(summary));
	CHECK(summary.starts_with("ERROR noisy: xxx"));
	CHECK(summary.find("FAIL noisy: 45 more messages\n") != std::string::npos);
	CHECK(summary.find("    log: line 19\n    log: 30 more lines\n") != std::string::npos);
	CHECK(ToJson(report).dump().size() > 100'000); // the data has everything
}

TEST_CASE("Scripting: a run that failed as a whole is an error in the JUnit XML")
{
	LuaTestReport report;
	report.Project = "Game";
	report.Problem = "1 script errors while loading; no test ran";
	LuaTestMessage message;
	message.File = "Tests/<Broken>.lua";
	message.Line = 2;
	message.Message = Hostile();
	report.LoadErrors.push_back(message);
	CHECK_FALSE(report.Succeeded());

	const std::string xml = ToJUnitXml(report);
	CHECK(IsWellFormed(xml));
	CHECK(xml.find("tests=\"1\" failures=\"0\" errors=\"1\"") != std::string::npos);
	CHECK(xml.find("name=\"test run\"") != std::string::npos);
	CHECK(xml.find("Tests/&lt;Broken&gt;.lua:2") != std::string::npos);
}

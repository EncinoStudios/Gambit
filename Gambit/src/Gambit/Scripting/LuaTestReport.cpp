#include "gbpch.h"

#include "Gambit/Scripting/LuaTestReport.h"

#include "Gambit/Core/Utf8.h"

namespace Gambit
{
	namespace
	{
		// The code points that XML 1.0 allows in a document.
		bool IsXmlCharacter(uint32_t codepoint) noexcept
		{
			return codepoint == 0x9 || codepoint == 0xA || codepoint == 0xD
				|| (codepoint >= 0x20 && codepoint <= 0xD7FF) || (codepoint >= 0xE000 && codepoint <= 0xFFFD)
				|| (codepoint >= 0x10000 && codepoint <= 0x10FFFF);
		}

		// The code point of the well-formed UTF-8 sequence at `index`, which advances past it.
		uint32_t DecodeNext(std::string_view text, size_t& index) noexcept
		{
			const auto lead = static_cast<unsigned char>(text[index++]);
			if (lead < 0x80)
			{
				return lead;
			}
			const int continuations = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : 1;
			uint32_t codepoint = lead & (0x3Fu >> continuations);
			for (int count = 0; count < continuations; ++count)
			{
				codepoint = (codepoint << 6) | (static_cast<unsigned char>(text[index++]) & 0x3Fu);
			}
			return codepoint;
		}

		// Text for an XML attribute or element. Characters that XML cannot hold are spelled "\xNN" or "\uNNNN". In an
		// attribute, white space is written as references, or a parser would turn it into spaces.
		std::string EscapeXml(std::string_view raw, bool attribute)
		{
			const std::string text = EscapeInvalidUtf8(raw);
			std::string escaped;
			escaped.reserve(text.size());
			for (size_t index = 0; index < text.size();)
			{
				const size_t start = index;
				const uint32_t codepoint = DecodeNext(text, index);
				switch (codepoint)
				{
					case '&':
						escaped += "&amp;";
						break;
					case '<':
						escaped += "&lt;";
						break;
					case '>':
						escaped += "&gt;";
						break;
					case '"':
						escaped += "&quot;";
						break;
					case '\r':
						escaped += "&#13;";
						break;
					case '\n':
						escaped += attribute ? "&#10;" : "\n";
						break;
					case '\t':
						escaped += attribute ? "&#9;" : "\t";
						break;
					default:
						if (IsXmlCharacter(codepoint))
						{
							escaped += std::string_view(text).substr(start, index - start);
						}
						else
						{
							escaped += codepoint < 0x100 ? std::format("\\x{:02X}", codepoint)
														 : std::format("\\u{:04X}", codepoint);
						}
						break;
				}
			}
			return escaped;
		}

		// One line of text: control characters are spelled out, so that a message cannot add lines of its own or send
		// sequences to a terminal.
		std::string OneLine(std::string_view raw)
		{
			std::string line;
			for (const char character : EscapeInvalidUtf8(raw))
			{
				const auto byte = static_cast<unsigned char>(character);
				if (character == '\n')
				{
					line += "\\n";
				}
				else if (character == '\t')
				{
					line += ' ';
				}
				else if (byte < 0x20 || byte == 0x7F)
				{
					line += std::format("\\x{:02X}", byte);
				}
				else
				{
					line += character;
				}
			}
			return line;
		}

		// The summary is for the eyes of people and the context of agents: of a test that fails everywhere or writes
		// pages it shows the beginning. The JSON and JUnit forms have everything.
		constexpr size_t MaxSummaryMessages = 10;
		constexpr size_t MaxSummaryLogLines = 20;
		constexpr size_t MaxSummaryLine = 600;

		std::string SummaryLine(std::string_view raw)
		{
			std::string line = OneLine(raw);
			if (line.size() > MaxSummaryLine)
			{
				size_t kept = MaxSummaryLine;
				while ((static_cast<unsigned char>(line[kept]) & 0xC0u) == 0x80u)
				{
					--kept; // not in the middle of a character
				}
				line.resize(kept);
				line += "...";
			}
			return line;
		}

		std::string Location(const LuaTestMessage& message)
		{
			if (message.File.empty())
			{
				return {};
			}
			return message.Line > 0 ? std::format("{}:{}: ", message.File, message.Line)
									: std::format("{}: ", message.File);
		}

		std::string Describe(const LuaTestMessage& message)
		{
			return std::format("{}{} (tick {})", Location(message), message.Message, message.Tick);
		}

		std::string IndentedLines(std::string_view text, std::string_view indent)
		{
			std::string lines;
			while (!text.empty())
			{
				const size_t end = text.find('\n');
				lines += std::format("{}{}\n", indent, OneLine(text.substr(0, end)));
				text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
			}
			return lines;
		}

		Json MessageJson(const LuaTestMessage& message)
		{
			Json json = Json::object();
			json["kind"] = message.IsError ? "error" : "failure";
			json["file"] = EscapeInvalidUtf8(message.File);
			json["line"] = message.Line;
			json["message"] = EscapeInvalidUtf8(message.Message);
			json["tick"] = message.Tick;
			if (!message.Traceback.empty())
			{
				json["traceback"] = EscapeInvalidUtf8(message.Traceback);
			}
			return json;
		}

		// "Tests/Doors/Open.lua" as a JUnit class name, "Tests.Doors.Open": CI systems take what follows the last dot
		// for the class and the rest for its package, and group the tests by them.
		std::string ClassName(std::string_view file)
		{
			std::string name(file.ends_with(".lua") ? file.substr(0, file.size() - 4) : file);
			std::ranges::replace(name, '.', '_');
			std::ranges::replace(name, '/', '.');
			return name;
		}

		// The <failure> and <error> elements of a test case.
		void AppendProblems(std::string& xml, const std::vector<LuaTestMessage>& messages)
		{
			for (const bool error : { false, true })
			{
				const auto first = std::ranges::find(messages, error, &LuaTestMessage::IsError);
				if (first == messages.end())
				{
					continue;
				}
				std::string body;
				for (const LuaTestMessage& message : messages)
				{
					if (message.IsError != error)
					{
						continue;
					}
					body += Describe(message) + "\n";
					if (!message.Traceback.empty())
					{
						body += message.Traceback + "\n";
					}
				}
				const char* element = error ? "error" : "failure";
				xml += std::format(
					"      <{} message=\"{}\" type=\"{}\">{}</{}>\n", element, EscapeXml(Describe(*first), true),
					error ? "ScriptError" : "Expectation", EscapeXml(body, false), element);
			}
		}
	}

	std::string_view ToString(LuaTestStatus status) noexcept
	{
		switch (status)
		{
			case LuaTestStatus::Passed:
				return "passed";
			case LuaTestStatus::Failed:
				return "failed";
			case LuaTestStatus::Error:
				return "error";
			case LuaTestStatus::Skipped:
				return "skipped";
		}
		return "error";
	}

	LuaTestSummary LuaTestReport::Summarize() const noexcept
	{
		LuaTestSummary summary;
		summary.Total = Tests.size();
		for (const LuaTestResult& test : Tests)
		{
			switch (test.Status)
			{
				case LuaTestStatus::Passed:
					++summary.Passed;
					summary.Unchecked += test.Expectations == 0 ? 1 : 0;
					break;
				case LuaTestStatus::Failed:
					++summary.Failed;
					break;
				case LuaTestStatus::Error:
					++summary.Errors;
					break;
				case LuaTestStatus::Skipped:
					++summary.Skipped;
					break;
			}
		}
		return summary;
	}

	bool LuaTestReport::Succeeded() const noexcept
	{
		const LuaTestSummary summary = Summarize();
		return Problem.empty() && summary.Total > 0 && summary.Failed == 0 && summary.Errors == 0;
	}

	Json ToJson(const LuaTestReport& report)
	{
		const LuaTestSummary summary = report.Summarize();
		Json json = Json::object();
		json["total"] = summary.Total;
		json["passed"] = summary.Passed;
		json["failed"] = summary.Failed;
		json["errors"] = summary.Errors;
		json["skipped"] = summary.Skipped;
		json["unchecked"] = summary.Unchecked;
		json["durationSeconds"] = report.Seconds;
		if (!report.Problem.empty())
		{
			json["problem"] = EscapeInvalidUtf8(report.Problem);
		}
		Json loadErrors = Json::array();
		for (const LuaTestMessage& message : report.LoadErrors)
		{
			loadErrors.push_back(MessageJson(message));
		}
		json["loadErrors"] = std::move(loadErrors);
		Json tests = Json::array();
		for (const LuaTestResult& test : report.Tests)
		{
			Json entry = Json::object();
			entry["name"] = EscapeInvalidUtf8(test.Name);
			entry["file"] = EscapeInvalidUtf8(test.File);
			entry["line"] = test.Line;
			entry["status"] = std::string(ToString(test.Status));
			entry["seed"] = test.Seed;
			entry["ticks"] = test.Ticks;
			entry["expectations"] = test.Expectations;
			entry["durationSeconds"] = test.Seconds;
			Json messages = Json::array();
			for (const LuaTestMessage& message : test.Messages)
			{
				messages.push_back(MessageJson(message));
			}
			entry["messages"] = std::move(messages);
			if (test.DroppedMessages > 0)
			{
				entry["droppedMessages"] = test.DroppedMessages;
			}
			Json log = Json::array();
			for (const std::string& line : test.Log)
			{
				log.push_back(EscapeInvalidUtf8(line));
			}
			entry["log"] = std::move(log);
			if (test.Status == LuaTestStatus::Skipped)
			{
				entry["skipReason"] = EscapeInvalidUtf8(test.SkipReason);
			}
			tests.push_back(std::move(entry));
		}
		json["tests"] = std::move(tests);
		return json;
	}

	std::string ToJUnitXml(const LuaTestReport& report)
	{
		const LuaTestSummary summary = report.Summarize();
		// A run that failed as a whole has a test case of its own, so that no CI system reads it as an empty success.
		const bool failedRun = !report.Problem.empty();
		const size_t tests = summary.Total + (failedRun ? 1 : 0);
		const size_t errors = summary.Errors + (failedRun ? 1 : 0);
		const std::string counts = std::format(
			"tests=\"{}\" failures=\"{}\" errors=\"{}\" skipped=\"{}\" time=\"{:.3f}\"", tests, summary.Failed, errors,
			summary.Skipped, report.Seconds);
		const std::string project = EscapeXml(report.Project, true);

		std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
		xml += std::format("<testsuites {}>\n", counts);
		xml += std::format("  <testsuite name=\"{}\" {}>\n", project, counts);
		if (failedRun)
		{
			xml += std::format("    <testcase name=\"test run\" classname=\"{}\" time=\"0.000\">\n", project);
			std::string body = report.Problem + "\n";
			for (const LuaTestMessage& message : report.LoadErrors)
			{
				body += Location(message) + message.Message + "\n" + message.Traceback + "\n";
			}
			xml += std::format(
				"      <error message=\"{}\" type=\"TestRun\">{}</error>\n", EscapeXml(report.Problem, true),
				EscapeXml(body, false));
			xml += "    </testcase>\n";
		}
		for (const LuaTestResult& test : report.Tests)
		{
			xml += std::format(
				"    <testcase name=\"{}\" classname=\"{}\" file=\"{}\" line=\"{}\" time=\"{:.3f}\"",
				EscapeXml(test.Name, true), EscapeXml(ClassName(test.File), true), EscapeXml(test.File, true),
				test.Line, test.Seconds);
			if (test.Messages.empty() && test.Log.empty() && test.Status != LuaTestStatus::Skipped)
			{
				xml += "/>\n";
				continue;
			}
			xml += ">\n";
			if (test.Status == LuaTestStatus::Skipped)
			{
				xml += std::format("      <skipped message=\"{}\"/>\n", EscapeXml(test.SkipReason, true));
			}
			AppendProblems(xml, test.Messages);
			if (!test.Log.empty())
			{
				std::string log;
				for (const std::string& line : test.Log)
				{
					log += line + "\n";
				}
				xml += std::format("      <system-out>{}</system-out>\n", EscapeXml(log, false));
			}
			xml += "    </testcase>\n";
		}
		xml += "  </testsuite>\n</testsuites>\n";
		return xml;
	}

	std::string FormatSummary(const LuaTestReport& report)
	{
		std::string text;
		for (const LuaTestMessage& message : report.LoadErrors)
		{
			text += std::format("ERROR {}{}\n", OneLine(Location(message)), OneLine(message.Message));
			text += IndentedLines(message.Traceback, "    ");
		}
		for (const LuaTestResult& test : report.Tests)
		{
			if (test.Status == LuaTestStatus::Passed)
			{
				continue;
			}
			const std::string name = OneLine(test.Name);
			if (test.Status == LuaTestStatus::Skipped)
			{
				text +=
					std::format("SKIP {} ({}:{}): {}\n", name, OneLine(test.File), test.Line, OneLine(test.SkipReason));
				continue;
			}
			// Errors first: they are often why the expectations do not hold.
			size_t shown = 0;
			for (const bool errors : { true, false })
			{
				for (const LuaTestMessage& message : test.Messages)
				{
					if (message.IsError != errors || shown == MaxSummaryMessages)
					{
						continue;
					}
					++shown;
					text += std::format("{} {}: {}\n", errors ? "ERROR" : "FAIL", name, SummaryLine(Describe(message)));
					if (errors)
					{
						text += IndentedLines(message.Traceback, "    ");
					}
				}
			}
			if (const uint64_t more = test.DroppedMessages + (test.Messages.size() - shown); more > 0)
			{
				text += std::format("FAIL {}: {} more messages\n", name, more);
			}
			const size_t logLines = std::min(test.Log.size(), MaxSummaryLogLines);
			for (const std::string& line : std::span(test.Log).first(logLines))
			{
				text += std::format("    log: {}\n", SummaryLine(line));
			}
			if (test.Log.size() > logLines)
			{
				text += std::format("    log: {} more lines\n", test.Log.size() - logLines);
			}
		}
		if (!report.Problem.empty())
		{
			text += std::format("FAILED: {}\n", OneLine(report.Problem));
		}
		const LuaTestSummary summary = report.Summarize();
		text += std::format(
			"{} tests: {} passed{}, {} failed, {} errors, {} skipped in {:.2f}s", summary.Total, summary.Passed,
			summary.Unchecked > 0 ? std::format(" ({} without an expectation)", summary.Unchecked) : std::string(),
			summary.Failed, summary.Errors, summary.Skipped, report.Seconds);
		return text;
	}
}

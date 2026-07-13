#include "RE/Skyrim.h"
#include "REX/W32/KERNEL32.h"
#include "SKSE/SKSE.h"

#include <Windows.h>

#include "MinHook.h"
#include "spdlog/sinks/basic_file_sink.h"

#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#ifdef MEM_COMMIT
#	undef MEM_COMMIT
#endif
#ifdef PAGE_NOACCESS
#	undef PAGE_NOACCESS
#endif

namespace
{
	using namespace std::literals;

	constexpr auto PLUGIN_NAME = "WaterReflectionsEngineFix"sv;
	constexpr auto PLUGIN_DISPLAY_NAME = "Skyrim Water Reflections Engine Fix"sv;
	constexpr auto PLUGIN_VERSION_LABEL = "0.9.2-beta"sv;
	constexpr auto LOG_FILE_NAME = "WaterReflectionsEngineFix.log"sv;
	constexpr auto INI_FILE_NAME = "WaterReflectionsEngineFix.ini"sv;

	constexpr REL::Version SUPPORTED_RUNTIME{ 1, 6, 1170, 0 };

	constexpr std::uintptr_t MIN_CANONICAL_POINTER = 0x10000;

	// SkyrimSE 1.6.1170 anchors. Whole-binary xrefs establish 0x5202B0 as the sole
	// reflections constructor and +0x40 writer, with no repoint or clone path.
	constexpr std::uintptr_t BS_WATER_SHADER_MATERIAL_VTABLE_RVA = 0x1AC02F8;
	constexpr std::uintptr_t BS_WATER_SHADER_MATERIAL_DTOR_WRAPPER_RVA = 0x14EE970;
	constexpr std::uintptr_t TES_WATER_REFLECTIONS_DTOR_RVA = 0x527480;
	constexpr std::uintptr_t TES_WATER_REFLECTIONS_CTOR_STORE_RVA = 0x5202B0;
	constexpr std::uintptr_t TES_WATER_REFLECTIONS_WATER_MATERIAL_OFFSET = 0x40;
	constexpr std::uintptr_t BS_REFCOUNT_OFFSET = 0x8;
	constexpr std::uint32_t  MAX_REFCOUNT_CAS_ATTEMPTS = 16;
	constexpr std::size_t    REFLECTIONS_RECORD_CAPACITY = 1024;
	constexpr std::uintptr_t REFLECTIONS_RECORD_RESERVED = 1;

	constexpr std::array<std::uint8_t, 15> BS_WATER_SHADER_MATERIAL_DTOR_WRAPPER_BYTES{
		0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0xDA, 0x48, 0x8B, 0xF9
	};
	constexpr std::array<std::uint8_t, 15> TES_WATER_REFLECTIONS_DTOR_BYTES{
		0x40, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x48, 0xC7, 0x44, 0x24, 0x20, 0xFE, 0xFF, 0xFF, 0xFF
	};
	constexpr std::array<std::uint8_t, 16> TES_WATER_REFLECTIONS_CTOR_ENTRY_BYTES{
		0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x4B, 0x08, 0x55, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x50, 0x49, 0xC7
	};

	using MaterialDtorWrapper_t = void*(__fastcall*)(void*, std::uint32_t);
	using ReflectionsCtor_t = void*(__fastcall*)(void*, void*, void*, std::uintptr_t, std::uintptr_t);
	using ReflectionsDtor_t = void(__fastcall*)(void*);

	struct Config
	{
		bool          enableReflectionsMaterialRefcount{ true };
		bool          logRefcountSummary{ false };
		std::uint32_t summaryEveryN{ 512 };
	};

	struct RepairState
	{
		ReflectionsCtor_t ctorOriginal{ nullptr };
		ReflectionsDtor_t dtorOriginal{ nullptr };
		std::atomic_bool  installAttempted{ false };
		std::atomic_bool  armed{ false };
		std::atomic_bool  wscfDetectionLogged{ false };
		std::atomic_bool  recordTableFullLogged{ false };
	};

	struct ReflectionsMaterialRecord
	{
		std::atomic<std::uintptr_t> reflections{ 0 };
		std::atomic<std::uintptr_t> material{ 0 };
	};

	struct RepairTelemetry
	{
		std::atomic<std::uint64_t> ctorHits{ 0 };
		std::atomic<std::uint64_t> dtorHits{ 0 };
		std::atomic<std::uint64_t> addRefs{ 0 };
		std::atomic<std::uint64_t> decRefs{ 0 };
		std::atomic<std::uint64_t> zeroCrossings{ 0 };
		std::atomic<std::uint64_t> invalidMaterials{ 0 };
		std::atomic<std::uint64_t> addRefFailures{ 0 };
		std::atomic<std::uint64_t> decRefFailures{ 0 };
		std::atomic<std::uint64_t> interlockedFailures{ 0 };
		std::atomic<std::uint64_t> recordTableFull{ 0 };
		std::atomic<std::uint64_t> decRefSkippedNoRecord{ 0 };
		std::atomic<std::uint64_t> recordMaterialMismatches{ 0 };
		std::atomic<std::int64_t>  netRepairRefs{ 0 };
		std::atomic<std::uint64_t> lastSummaryEvent{ 0 };
	};

	Config          g_config;
	RepairState     g_repair;
	RepairTelemetry g_telemetry;
	std::array<ReflectionsMaterialRecord, REFLECTIONS_RECORD_CAPACITY> g_reflectionsMaterialRecords{};

	std::string_view Trim(std::string_view a_value)
	{
		while (!a_value.empty() && std::isspace(static_cast<unsigned char>(a_value.front())) != 0) {
			a_value.remove_prefix(1);
		}
		while (!a_value.empty() && std::isspace(static_cast<unsigned char>(a_value.back())) != 0) {
			a_value.remove_suffix(1);
		}
		return a_value;
	}

	std::string_view StripComment(std::string_view a_line)
	{
		const auto semicolon = a_line.find(';');
		const auto hash = a_line.find('#');
		auto cut = std::min(semicolon, hash);
		return Trim(cut == std::string_view::npos ? a_line : a_line.substr(0, cut));
	}

	bool ParseBool(std::string_view a_value, bool a_default)
	{
		std::string value{ Trim(a_value) };
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
			return static_cast<char>(std::tolower(c));
		});

		if (value == "1" || value == "true" || value == "yes" || value == "on") {
			return true;
		}
		if (value == "0" || value == "false" || value == "no" || value == "off") {
			return false;
		}
		return a_default;
	}

	std::uint32_t ParseUInt(std::string_view a_value, std::uint32_t a_default)
	{
		auto text = Trim(a_value);
		std::uint32_t parsed = 0;
		const auto* first = text.data();
		const auto* last = first + text.size();
		const auto result = std::from_chars(first, last, parsed);
		return result.ec == std::errc{} ? parsed : a_default;
	}

	std::filesystem::path PluginConfigPath()
	{
		return std::filesystem::path("Data") / "SKSE" / "Plugins" / std::string(INI_FILE_NAME);
	}

	void LoadConfig()
	{
		g_config = Config{};

		std::ifstream file(PluginConfigPath());
		if (!file) {
			SKSE::log::warn("Config file not found at {}; using built-in defaults", PluginConfigPath().string());
			return;
		}

		std::string section;
		std::string line;
		while (std::getline(file, line)) {
			const auto clean = StripComment(line);
			if (clean.empty()) {
				continue;
			}

			if (clean.front() == '[' && clean.back() == ']') {
				section = std::string{ Trim(std::string_view(clean).substr(1, clean.size() - 2)) };
				std::transform(section.begin(), section.end(), section.begin(), [](unsigned char c) {
					return static_cast<char>(std::tolower(c));
				});
				continue;
			}

			const auto eq = clean.find('=');
			if (eq == std::string_view::npos) {
				continue;
			}

			std::string key{ Trim(clean.substr(0, eq)) };
			const auto value = Trim(clean.substr(eq + 1));
			std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
				return static_cast<char>(std::tolower(c));
			});

			if (section.empty() || section == "general" || section == "telemetry") {
				if (key == "enabled" || key == "enablerepair" || key == "enablereflectionsmaterialrefcount") {
					g_config.enableReflectionsMaterialRefcount =
						ParseBool(value, g_config.enableReflectionsMaterialRefcount);
				} else if (key == "logrefcountsummary") {
					g_config.logRefcountSummary = ParseBool(value, g_config.logRefcountSummary);
				} else if (key == "summaryeveryn") {
					g_config.summaryEveryN = std::max<std::uint32_t>(1, ParseUInt(value, g_config.summaryEveryN));
				}
			}
		}

		SKSE::log::info(
			"Config: EnableReflectionsMaterialRefcount={} LogRefcountSummary={} SummaryEveryN={}",
			g_config.enableReflectionsMaterialRefcount,
			g_config.logRefcountSummary,
			g_config.summaryEveryN);
	}

	std::string ByteArrayLabel(std::span<const std::uint8_t> a_bytes)
	{
		std::string result;
		result.reserve(a_bytes.size() * 3);
		for (auto byte : a_bytes) {
			if (!result.empty()) {
				result.push_back(' ');
			}
			result += std::format("{:02X}", byte);
		}
		return result;
	}

	bool IsCanonicalPointerValue(const void* a_pointer)
	{
		const auto value = reinterpret_cast<std::uintptr_t>(a_pointer);
		return value >= MIN_CANONICAL_POINTER && value < 0x0000800000000000ULL && (value % alignof(void*)) == 0;
	}

	bool TryQueryAccessibleRegion(
		const void* a_pointer,
		std::size_t a_size,
		REX::W32::MEMORY_BASIC_INFORMATION& a_info)
	{
		if (!IsCanonicalPointerValue(a_pointer)) {
			return false;
		}

		a_info = {};
		if (REX::W32::VirtualQuery(a_pointer, std::addressof(a_info), sizeof(a_info)) == 0) {
			return false;
		}
		if (a_info.state != REX::W32::MEM_COMMIT) {
			return false;
		}
		constexpr auto pageGuard = 0x00000100u;
		if ((a_info.protect & REX::W32::PAGE_NOACCESS) != 0 || (a_info.protect & pageGuard) != 0) {
			return false;
		}

		const auto begin = reinterpret_cast<std::uintptr_t>(a_pointer);
		const auto regionBegin = reinterpret_cast<std::uintptr_t>(a_info.baseAddress);
		if (begin < regionBegin) {
			return false;
		}

		const auto offset = begin - regionBegin;
		if (offset > a_info.regionSize) {
			return false;
		}
		const auto remaining = a_info.regionSize - offset;
		return a_size == 0 || remaining >= a_size;
	}

	bool IsReadablePointer(const void* a_pointer, std::size_t a_size = sizeof(void*))
	{
		REX::W32::MEMORY_BASIC_INFORMATION info{};
		return TryQueryAccessibleRegion(a_pointer, a_size, info);
	}

	bool IsWritablePointer(const void* a_pointer, std::size_t a_size = sizeof(void*))
	{
		REX::W32::MEMORY_BASIC_INFORMATION info{};
		if (!TryQueryAccessibleRegion(a_pointer, a_size, info)) {
			return false;
		}

		constexpr auto pageReadWrite = 0x00000004u;
		constexpr auto pageWriteCopy = 0x00000008u;
		constexpr auto pageExecuteReadWrite = 0x00000040u;
		constexpr auto pageExecuteWriteCopy = 0x00000080u;
		const auto protect = info.protect & 0xFFu;
		return protect == pageReadWrite || protect == pageWriteCopy || protect == pageExecuteReadWrite ||
		       protect == pageExecuteWriteCopy;
	}

	bool TryReadPointerField(std::uintptr_t a_base, std::uintptr_t a_offset, std::uintptr_t& a_value)
	{
		a_value = 0;
		if (a_base > (std::numeric_limits<std::uintptr_t>::max() - a_offset)) {
			return false;
		}

		const auto field = a_base + a_offset;
		if (!IsReadablePointer(reinterpret_cast<const void*>(field), sizeof(std::uintptr_t))) {
			return false;
		}

		__try {
			a_value = *reinterpret_cast<const std::uintptr_t*>(field);
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			a_value = 0;
			return false;
		}
	}

	bool IsWritableUInt32Field(std::uintptr_t a_base, std::uintptr_t a_offset)
	{
		if (a_base > (std::numeric_limits<std::uintptr_t>::max() - a_offset)) {
			return false;
		}
		return IsWritablePointer(reinterpret_cast<const void*>(a_base + a_offset), sizeof(std::uint32_t));
	}

	std::string CodeBytesLabel(std::uintptr_t a_address, std::size_t a_count)
	{
		std::string result;
		result.reserve(a_count * 3);
		if (!IsReadablePointer(reinterpret_cast<const void*>(a_address), a_count)) {
			return "<unreadable>";
		}

		const auto* bytes = reinterpret_cast<const std::uint8_t*>(a_address);
		for (std::size_t i = 0; i < a_count; ++i) {
			if (!result.empty()) {
				result.push_back(' ');
			}
			result += std::format("{:02X}", bytes[i]);
		}
		return result;
	}

	bool MatchesBytes(std::uintptr_t a_address, std::span<const std::uint8_t> a_expected)
	{
		if (!IsReadablePointer(reinterpret_cast<const void*>(a_address), a_expected.size())) {
			return false;
		}

		__try {
			const auto* bytes = reinterpret_cast<const std::uint8_t*>(a_address);
			return std::equal(a_expected.begin(), a_expected.end(), bytes);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}

	bool VerifyBytes(std::string_view a_label, std::uintptr_t a_rva, std::span<const std::uint8_t> a_expected)
	{
		const auto address = REL::Module::get().base() + a_rva;
		if (MatchesBytes(address, a_expected)) {
			SKSE::log::info("{} byte check passed at SkyrimSE.exe+0x{:X}", a_label, a_rva);
			return true;
		}

		SKSE::log::critical(
			"{} byte check failed at SkyrimSE.exe+0x{:X}. expected=[{}] found=[{}]",
			a_label,
			a_rva,
			ByteArrayLabel(a_expected),
			CodeBytesLabel(address, a_expected.size()));
		return false;
	}

	bool IsExpectedWaterShaderMaterial(std::uintptr_t a_material, std::uintptr_t& a_vtable)
	{
		a_vtable = 0;
		if (a_material == 0 || !IsCanonicalPointerValue(reinterpret_cast<const void*>(a_material))) {
			return false;
		}
		if (!TryReadPointerField(a_material, 0, a_vtable)) {
			return false;
		}
		return a_vtable == REL::Module::get().base() + BS_WATER_SHADER_MATERIAL_VTABLE_RVA;
	}

	bool TryInterlockedIncrementRefcount(std::uintptr_t a_material)
	{
		if (!IsWritableUInt32Field(a_material, BS_REFCOUNT_OFFSET)) {
			return false;
		}

		const auto field = a_material + BS_REFCOUNT_OFFSET;
		__try {
			(void)::InterlockedIncrement(reinterpret_cast<volatile LONG*>(field));
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}

	bool TryInterlockedDecrementRefcount(
		std::uintptr_t a_material,
		std::uint32_t& a_oldRefcount,
		std::uint32_t& a_newRefcount)
	{
		a_oldRefcount = 0;
		a_newRefcount = 0;
		if (!IsWritableUInt32Field(a_material, BS_REFCOUNT_OFFSET)) {
			return false;
		}

		const auto field = reinterpret_cast<volatile LONG*>(a_material + BS_REFCOUNT_OFFSET);
		__try {
			// Bound contention work in the destructor path; failure leaves an extra reference
			// rather than risking an underflow or an unbounded spin.
			for (std::uint32_t attempt = 0; attempt < MAX_REFCOUNT_CAS_ATTEMPTS; ++attempt) {
				const auto observed = ::InterlockedCompareExchange(field, 0, 0);
				if (observed <= 0) {
					return false;
				}

				const auto desired = observed - 1;
				const auto previous = ::InterlockedCompareExchange(field, desired, observed);
				if (previous == observed) {
					a_oldRefcount = static_cast<std::uint32_t>(observed);
					a_newRefcount = static_cast<std::uint32_t>(desired);
					return true;
				}
				_mm_pause();
			}
			return false;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			a_oldRefcount = 0;
			a_newRefcount = 0;
			return false;
		}
	}

	void LogRefcountSummary(std::string_view a_reason)
	{
		SKSE::log::info(
			"Refcount summary [{}]: armed={} ctorHits={} dtorHits={} addRefs={} decRefs={} netRepairRefs={} zeroCrossings={} invalidMaterials={} addRefFailures={} decRefFailures={} interlockedFailures={} recordTableFull={} decRefSkippedNoRecord={} recordMaterialMismatches={}",
			a_reason,
			g_repair.armed.load(std::memory_order_acquire),
			g_telemetry.ctorHits.load(std::memory_order_relaxed),
			g_telemetry.dtorHits.load(std::memory_order_relaxed),
			g_telemetry.addRefs.load(std::memory_order_relaxed),
			g_telemetry.decRefs.load(std::memory_order_relaxed),
			g_telemetry.netRepairRefs.load(std::memory_order_relaxed),
			g_telemetry.zeroCrossings.load(std::memory_order_relaxed),
			g_telemetry.invalidMaterials.load(std::memory_order_relaxed),
			g_telemetry.addRefFailures.load(std::memory_order_relaxed),
			g_telemetry.decRefFailures.load(std::memory_order_relaxed),
			g_telemetry.interlockedFailures.load(std::memory_order_relaxed),
			g_telemetry.recordTableFull.load(std::memory_order_relaxed),
			g_telemetry.decRefSkippedNoRecord.load(std::memory_order_relaxed),
			g_telemetry.recordMaterialMismatches.load(std::memory_order_relaxed));
	}

	void MaybeLogRefcountSummary(std::string_view a_reason)
	{
		if (!g_config.logRefcountSummary || g_config.summaryEveryN == 0) {
			return;
		}

		const auto events =
			g_telemetry.addRefs.load(std::memory_order_relaxed) + g_telemetry.decRefs.load(std::memory_order_relaxed);
		if (events == 0 || (events % g_config.summaryEveryN) != 0) {
			return;
		}

		auto previous = g_telemetry.lastSummaryEvent.load(std::memory_order_relaxed);
		while (events > previous) {
			if (g_telemetry.lastSummaryEvent.compare_exchange_weak(
					previous,
					events,
					std::memory_order_acq_rel,
					std::memory_order_relaxed)) {
				LogRefcountSummary(a_reason);
				return;
			}
		}
	}

	void DestroyMaterialViaScalarDeletingDtor(std::uintptr_t a_material)
	{
		if (a_material == 0) {
			return;
		}

		const auto dtorAddress = REL::Module::get().base() + BS_WATER_SHADER_MATERIAL_DTOR_WRAPPER_RVA;
		auto* dtor = reinterpret_cast<MaterialDtorWrapper_t>(dtorAddress);
		(void)dtor(reinterpret_cast<void*>(a_material), 1);
	}

	ReflectionsMaterialRecord* ReserveReflectionsMaterialRecord()
	{
		for (auto& record : g_reflectionsMaterialRecords) {
			std::uintptr_t expected = 0;
			if (record.reflections.compare_exchange_strong(
					expected,
					REFLECTIONS_RECORD_RESERVED,
					std::memory_order_acq_rel,
					std::memory_order_acquire)) {
				return std::addressof(record);
			}
		}
		return nullptr;
	}

	void ReleaseReflectionsMaterialRecord(ReflectionsMaterialRecord& a_record)
	{
		a_record.material.store(0, std::memory_order_relaxed);
		a_record.reflections.store(0, std::memory_order_release);
	}

	void ActivateReflectionsMaterialRecord(
		ReflectionsMaterialRecord& a_record,
		std::uintptr_t a_reflections,
		std::uintptr_t a_material)
	{
		a_record.material.store(a_material, std::memory_order_relaxed);
		a_record.reflections.store(a_reflections, std::memory_order_release);
	}

	bool ConsumeReflectionsMaterialRecord(std::uintptr_t a_reflections, std::uintptr_t& a_material)
	{
		a_material = 0;
		if (a_reflections == 0) {
			return false;
		}

		for (auto& record : g_reflectionsMaterialRecords) {
			if (record.reflections.load(std::memory_order_acquire) != a_reflections) {
				continue;
			}

			std::uintptr_t expected = a_reflections;
			if (!record.reflections.compare_exchange_strong(
					expected,
					REFLECTIONS_RECORD_RESERVED,
					std::memory_order_acq_rel,
					std::memory_order_acquire)) {
				continue;
			}

			a_material = record.material.exchange(0, std::memory_order_acq_rel);
			record.reflections.store(0, std::memory_order_release);
			return true;
		}
		return false;
	}

	void AddRefStoredReflectionsMaterial(std::uintptr_t a_reflections)
	{
		if (!g_repair.armed.load(std::memory_order_acquire) || a_reflections == 0) {
			return;
		}

		std::uintptr_t material = 0;
		if (!TryReadPointerField(a_reflections, TES_WATER_REFLECTIONS_WATER_MATERIAL_OFFSET, material) || material == 0) {
			g_telemetry.addRefFailures.fetch_add(1, std::memory_order_relaxed);
			return;
		}

		std::uintptr_t materialVtable = 0;
		if (!IsExpectedWaterShaderMaterial(material, materialVtable)) {
			g_telemetry.invalidMaterials.fetch_add(1, std::memory_order_relaxed);
			g_telemetry.addRefFailures.fetch_add(1, std::memory_order_relaxed);
			return;
		}

		auto* record = ReserveReflectionsMaterialRecord();
		if (!record) {
			g_telemetry.recordTableFull.fetch_add(1, std::memory_order_relaxed);
			if (!g_repair.recordTableFullLogged.exchange(true, std::memory_order_acq_rel)) {
				SKSE::log::warn(
					"Reflections material record table is full; leaving this object unrepaired rather than creating an unmatched reference");
			}
			return;
		}

		if (!TryInterlockedIncrementRefcount(material)) {
			ReleaseReflectionsMaterialRecord(*record);
			g_telemetry.interlockedFailures.fetch_add(1, std::memory_order_relaxed);
			g_telemetry.addRefFailures.fetch_add(1, std::memory_order_relaxed);
			return;
		}

		ActivateReflectionsMaterialRecord(*record, a_reflections, material);
		g_telemetry.addRefs.fetch_add(1, std::memory_order_relaxed);
		g_telemetry.netRepairRefs.fetch_add(1, std::memory_order_relaxed);
		MaybeLogRefcountSummary("periodic-addref");
	}

	void DecRefCapturedReflectionsMaterial(std::uintptr_t a_material)
	{
		if (!g_repair.armed.load(std::memory_order_acquire) || a_material == 0) {
			return;
		}

		std::uintptr_t materialVtable = 0;
		if (!IsExpectedWaterShaderMaterial(a_material, materialVtable)) {
			g_telemetry.invalidMaterials.fetch_add(1, std::memory_order_relaxed);
			g_telemetry.decRefFailures.fetch_add(1, std::memory_order_relaxed);
			return;
		}

		std::uint32_t oldRefcount = 0;
		std::uint32_t newRefcount = 0;
		if (!TryInterlockedDecrementRefcount(a_material, oldRefcount, newRefcount)) {
			g_telemetry.interlockedFailures.fetch_add(1, std::memory_order_relaxed);
			g_telemetry.decRefFailures.fetch_add(1, std::memory_order_relaxed);
			return;
		}

		g_telemetry.decRefs.fetch_add(1, std::memory_order_relaxed);
		g_telemetry.netRepairRefs.fetch_sub(1, std::memory_order_relaxed);
		if (oldRefcount == 1) {
			g_telemetry.zeroCrossings.fetch_add(1, std::memory_order_relaxed);
			DestroyMaterialViaScalarDeletingDtor(a_material);
		}
		MaybeLogRefcountSummary("periodic-decref");
	}

	void* ReflectionsCtorHook(
		void* a_this,
		void* a_arg2,
		void* a_material,
		std::uintptr_t a_flags,
		std::uintptr_t a_arg5)
	{
		void* result = a_this;
		if (g_repair.ctorOriginal) {
			result = g_repair.ctorOriginal(a_this, a_arg2, a_material, a_flags, a_arg5);
		}

		g_telemetry.ctorHits.fetch_add(1, std::memory_order_relaxed);
		const auto reflections = reinterpret_cast<std::uintptr_t>(a_this ? a_this : result);
		AddRefStoredReflectionsMaterial(reflections);
		return result;
	}

	void ReflectionsDtorHook(void* a_this)
	{
		g_telemetry.dtorHits.fetch_add(1, std::memory_order_relaxed);
		const auto reflections = reinterpret_cast<std::uintptr_t>(a_this);
		std::uintptr_t capturedMaterial = 0;
		TryReadPointerField(reflections, TES_WATER_REFLECTIONS_WATER_MATERIAL_OFFSET, capturedMaterial);

		std::uintptr_t recordedMaterial = 0;
		const auto hasRecord = ConsumeReflectionsMaterialRecord(reflections, recordedMaterial);

		if (g_repair.dtorOriginal) {
			g_repair.dtorOriginal(a_this);
		}

		if (!hasRecord) {
			if (g_repair.armed.load(std::memory_order_acquire)) {
				g_telemetry.decRefSkippedNoRecord.fetch_add(1, std::memory_order_relaxed);
			}
			return;
		}

		if (recordedMaterial == 0 || recordedMaterial != capturedMaterial) {
			g_telemetry.recordMaterialMismatches.fetch_add(1, std::memory_order_relaxed);
			return;
		}

		DecRefCapturedReflectionsMaterial(recordedMaterial);
	}

	std::string_view MinHookStatusLabel(MH_STATUS a_status)
	{
		const auto* label = MH_StatusToString(a_status);
		return label ? std::string_view(label) : "unknown MinHook status"sv;
	}

	void CleanupHook(std::uintptr_t a_address)
	{
		if (a_address == 0) {
			return;
		}
		(void)MH_DisableHook(reinterpret_cast<void*>(a_address));
		(void)MH_RemoveHook(reinterpret_cast<void*>(a_address));
	}

	bool PublicWaterShaderCrashFixLoaded()
	{
		return REX::W32::GetModuleHandleW(L"watershadercrashfix.dll") != nullptr;
	}

	void LogWaterShaderCrashFixCompatibilityIfPresent(std::string_view a_phase)
	{
		if (!PublicWaterShaderCrashFixLoaded()) {
			return;
		}

		bool expected = false;
		if (g_repair.wscfDetectionLogged.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
			SKSE::log::info(
				"watershadercrashfix.dll detected at {}: compatible; no hook overlap. WSCF's claim-site guard remains useful defense in depth.",
				a_phase);
		}
	}

	bool InstallReflectionsMaterialRepair()
	{
		if (!g_config.enableReflectionsMaterialRefcount) {
			SKSE::log::info("Reflections material counted-ref repair disabled by config");
			return true;
		}

		bool expected = false;
		if (!g_repair.installAttempted.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
			return true;
		}

		LogWaterShaderCrashFixCompatibilityIfPresent("repair install");

		if (!VerifyBytes(
				"BSWaterShaderMaterial scalar deleting destructor",
				BS_WATER_SHADER_MATERIAL_DTOR_WRAPPER_RVA,
				BS_WATER_SHADER_MATERIAL_DTOR_WRAPPER_BYTES) ||
			!VerifyBytes("TESWaterReflections constructor", TES_WATER_REFLECTIONS_CTOR_STORE_RVA, TES_WATER_REFLECTIONS_CTOR_ENTRY_BYTES) ||
			!VerifyBytes("TESWaterReflections destructor", TES_WATER_REFLECTIONS_DTOR_RVA, TES_WATER_REFLECTIONS_DTOR_BYTES)) {
			SKSE::log::critical(
				"{} byte verification failed; repair will not arm, but plugin load will continue",
				PLUGIN_NAME);
			return true;
		}

		const auto initStatus = MH_Initialize();
		if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED) {
			SKSE::log::critical("MinHook initialize failed: {}", MinHookStatusLabel(initStatus));
			return false;
		}

		const auto moduleBase = REL::Module::get().base();
		const auto ctorAddress = moduleBase + TES_WATER_REFLECTIONS_CTOR_STORE_RVA;
		const auto dtorAddress = moduleBase + TES_WATER_REFLECTIONS_DTOR_RVA;

		void* ctorOriginal = nullptr;
		const auto ctorCreateStatus = MH_CreateHook(
			reinterpret_cast<void*>(ctorAddress),
			reinterpret_cast<void*>(ReflectionsCtorHook),
			std::addressof(ctorOriginal));
		if (ctorCreateStatus != MH_OK || ctorOriginal == nullptr) {
			SKSE::log::critical(
				"MinHook create failed for TESWaterReflections constructor at SkyrimSE.exe+0x{:X}: {}",
				TES_WATER_REFLECTIONS_CTOR_STORE_RVA,
				MinHookStatusLabel(ctorCreateStatus));
			return false;
		}

		void* dtorOriginal = nullptr;
		const auto dtorCreateStatus = MH_CreateHook(
			reinterpret_cast<void*>(dtorAddress),
			reinterpret_cast<void*>(ReflectionsDtorHook),
			std::addressof(dtorOriginal));
		if (dtorCreateStatus != MH_OK || dtorOriginal == nullptr) {
			SKSE::log::critical(
				"MinHook create failed for TESWaterReflections destructor at SkyrimSE.exe+0x{:X}: {}",
				TES_WATER_REFLECTIONS_DTOR_RVA,
				MinHookStatusLabel(dtorCreateStatus));
			CleanupHook(ctorAddress);
			return false;
		}

		g_repair.ctorOriginal = reinterpret_cast<ReflectionsCtor_t>(ctorOriginal);
		g_repair.dtorOriginal = reinterpret_cast<ReflectionsDtor_t>(dtorOriginal);

		const auto ctorEnableStatus = MH_EnableHook(reinterpret_cast<void*>(ctorAddress));
		if (ctorEnableStatus != MH_OK) {
			SKSE::log::critical(
				"MinHook enable failed for TESWaterReflections constructor at SkyrimSE.exe+0x{:X}: {}",
				TES_WATER_REFLECTIONS_CTOR_STORE_RVA,
				MinHookStatusLabel(ctorEnableStatus));
			g_repair.ctorOriginal = nullptr;
			g_repair.dtorOriginal = nullptr;
			CleanupHook(ctorAddress);
			CleanupHook(dtorAddress);
			return false;
		}

		const auto dtorEnableStatus = MH_EnableHook(reinterpret_cast<void*>(dtorAddress));
		if (dtorEnableStatus != MH_OK) {
			SKSE::log::critical(
				"MinHook enable failed for TESWaterReflections destructor at SkyrimSE.exe+0x{:X}: {}",
				TES_WATER_REFLECTIONS_DTOR_RVA,
				MinHookStatusLabel(dtorEnableStatus));
			g_repair.ctorOriginal = nullptr;
			g_repair.dtorOriginal = nullptr;
			CleanupHook(ctorAddress);
			CleanupHook(dtorAddress);
			return false;
		}

		g_repair.armed.store(true, std::memory_order_release);
		SKSE::log::info(
			"{} armed: ctor=SkyrimSE.exe+0x{:X} dtor=SkyrimSE.exe+0x{:X} materialDtor=SkyrimSE.exe+0x{:X}",
			PLUGIN_NAME,
			TES_WATER_REFLECTIONS_CTOR_STORE_RVA,
			TES_WATER_REFLECTIONS_DTOR_RVA,
			BS_WATER_SHADER_MATERIAL_DTOR_WRAPPER_RVA);
		return true;
	}

	void OnSKSEMessage(SKSE::MessagingInterface::Message* a_message)
	{
		if (!a_message) {
			return;
		}

		if (a_message->type == SKSE::MessagingInterface::kPostLoad) {
			LogWaterShaderCrashFixCompatibilityIfPresent("SKSE post-load");
		}

		if (!g_config.logRefcountSummary) {
			return;
		}

		switch (a_message->type) {
		case SKSE::MessagingInterface::kNewGame:
			LogRefcountSummary("new-game");
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			LogRefcountSummary(a_message->data ? "post-load-game-success"sv : "post-load-game-failed"sv);
			break;
		case SKSE::MessagingInterface::kSaveGame:
			LogRefcountSummary("save-game");
			break;
		default:
			break;
		}
	}

	void InitLogger()
	{
		auto path = SKSE::log::log_directory();
		if (!path) {
			return;
		}

		*path /= LOG_FILE_NAME;
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
		auto log = std::make_shared<spdlog::logger>("global log"s, std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S:%e] %v"s);
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	InitLogger();
	SKSE::log::info("{} {} loading", PLUGIN_DISPLAY_NAME, PLUGIN_VERSION_LABEL);

	if (a_skse->IsEditor()) {
		SKSE::log::critical("{} refuses to load in the Creation Kit", PLUGIN_NAME);
		return false;
	}

	SKSE::Init(a_skse);
	LoadConfig();

	const auto runtime = a_skse->RuntimeVersion();
	if (runtime != SUPPORTED_RUNTIME) {
		SKSE::log::warn(
			"Unsupported runtime {}; {} is scoped to SkyrimSE.exe {} and will stand down",
			runtime.string("."sv),
			PLUGIN_NAME,
			SUPPORTED_RUNTIME.string("."sv));
		return true;
	}

	if (!InstallReflectionsMaterialRepair()) {
		SKSE::log::critical(
			"{} could not arm safely and is standing down; the game continues without this repair. Water Shader Crash Fix, if installed, still guards the claim site.",
			PLUGIN_NAME);
		return true;
	}

	if (const auto messaging = SKSE::GetMessagingInterface(); messaging) {
		if (!messaging->RegisterListener(OnSKSEMessage)) {
			SKSE::log::warn("Failed to register SKSE messaging listener; repair remains armed, summary logs may be reduced");
		}
	} else {
		SKSE::log::warn("SKSE messaging interface unavailable; repair remains armed, summary logs may be reduced");
	}

	SKSE::log::info("{} loaded", PLUGIN_NAME);
	return true;
}

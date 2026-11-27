/*
 * QMud Project
 * Copyright (c) 2026 Panagiotis Kalogiratos (Nodens)
 *
 * File: WorldRuntime.h
 * Role: Core per-world runtime interfaces covering network I/O, output processing, triggers, aliases, timers, and
 * script integration.
 */

#ifndef QMUD_WORLDRUNTIME_H
#define QMUD_WORLDRUNTIME_H

#include "AnsiSgrParseUtils.h"
#include "AtomicSharedPtrCompat.h"
#include "GmcpProtocol.h"
#include "IndexedRingBuffer.h"
#include "LuaCallbackContinuation.h"
#include "LuaExecutor.h"
#include "MiniWindow.h"
#include "ReloadUtils.h"
#include "SoundEngine.h"
#include "SqliteCompat.h"
#include "TelnetProcessor.h"
#include "WorldOptions.h"
#include "WorldSocketService.h"
#include "XmlImportResult.h"
#include "helpers/VariableMapUtils.h"

#include <QByteArray>
#include <QColor>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFlags>
#include <QHash>
#include <QImage>
#include <QList>
#include <QMap>
#include <QMetaObject>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QStringDecoder>
#include <QVariant>
// ReSharper disable once CppUnusedIncludeDirective
#include <QVector>
#include <QtSql/QSqlQuery>
#include <array>
#include <atomic>
#include <chrono>
#include <coroutine>
#include <functional>
#include <iterator>
#include <list>
#include <memory>
#include <optional>
#include <span>
#include <utility>

class WorldDocument;
class SoundEngine;
class SoundEngineSession;
struct QMudNativeSoundRequest;
class QFileSystemWatcher;
class QTimer;
class LuaCallbackEngine;
class LuaCallbackRuntimeMutationAccess;
class ILuaExecutor;
class WorldCommandProcessor;
class WorldCommandProcessorMutationAccess;
struct LuaDeferredRuntimeMutationPlayback;
struct LuaDeferredRuntimeMutationBatchSequence;
struct CausalOutboundGroup;
struct LuaCallbackPreparedCausalSnapshotDelta;
namespace QMudMspProtocol
{
	struct Command;
}

/**
 * @brief Restores one captured runtime caller context around deferred work.
 *
 * The captured state is opaque so every deferred path uses WorldRuntime's single capture and restoration
 * implementation rather than maintaining parallel copies of the context fields.
 */
class RuntimeCallerContext final
{
	public:
		RuntimeCallerContext() = default;

		/**
		 * @brief Runs work with this captured caller context restored.
		 * @param work Work to run.
		 */
		void                   run(const std::function<void()> &work) const;
		/**
		 * @brief Checks whether this value contains a captured caller context.
		 * @return `true` when work can be run through the captured context.
		 */
		[[nodiscard]] explicit operator bool() const noexcept;

	private:
		/**
		 * @brief Creates a context around the authoritative runtime restoration runner.
		 * @param runner Runtime restoration runner.
		 */
		explicit RuntimeCallerContext(std::function<void(const std::function<void()> &)> runner);

		std::function<void(const std::function<void()> &)> m_runner;

		friend class WorldCommandProcessor;
		friend class WorldRuntime;
};

/**
 * @brief Transport transaction for one command and its post-write notification work.
 */
struct OutboundCommandTransaction
{
		enum class Outcome : quint8
		{
			PendingWrite,
			Accepted,
			Rejected
		};

		Outcome                    outcome{Outcome::PendingWrite};
		bool                       notificationFinished{false};
		bool                       discardPacketDebug{false};
		LuaCallbackSentObservation preWriteObservation;
		RuntimeCallerContext       callerContext;
		std::function<void()>      accepted;
		std::function<void()>      rejected;
		std::function<void()>      causalCompletion;

		/**
		 * @brief Resolves the physical write and runs its callback in the originating caller context.
		 * @param resolvedOutcome Accepted or rejected terminal outcome.
		 */
		void                       resolve(Outcome resolvedOutcome);
};

class WorldRuntimeTestAccess;
class WorldView;
class WorldOutputRenderModel;
class QUdpSocket;
class QTcpServer;
class tst_WorldRuntime_PluginLifecycle;
namespace QMudNativePluginRegistry
{
	struct NativeCallContext;
}
#ifdef QMUD_ENABLE_LUA_SCRIPTING
struct lua_State;
#endif

/**

 * @brief One accepted WindowResize operation in callback execution order.

 */
struct LuaCallbackMiniWindowResizeMutation
{
		int  width{0};
		int  height{0};
		long colour{-1};
};

/**
 * @brief Latest accepted WindowCreate transition for one callback-local miniwindow generation.
 *
 * WindowCreate reinitializes geometry and the backing surface while preserving fonts, images, z-order, and
 * optionally hotspots. Keeping that transition separate prevents unrelated state from being mistaken for a
 * whole-window replacement.
 */
struct LuaCallbackMiniWindowCreateMutation
{
		int                left{0};
		int                top{0};
		int                width{0};
		int                height{0};
		int                position{0};
		int                flags{0};
		QColor             background;
		QString            pluginId;
		QDateTime          installedAt;
		std::optional<int> zOrder;
		bool               clearHotspotsSinceBase{false};
		bool               freshIdentityRequested{false};
};

/**

 * @brief Presentation work required after an authoritative miniwindow mutation.

 */
enum class MiniWindowChangeEffect : quint8
{
	Visual = 0x01,
	Layout = 0x02
};
Q_DECLARE_FLAGS(MiniWindowChangeEffects, MiniWindowChangeEffect)
Q_DECLARE_OPERATORS_FOR_FLAGS(MiniWindowChangeEffects)

/**
 * @brief Applied semantic changes to one existing miniwindow for causal snapshot rebasing.
 *
 * Values are recorded only after the authoritative runtime accepts the callback mutation. Presentation surfaces
 * and layout state are intentionally absent because they are not input-critical callback state.
 */
struct LuaCallbackMiniWindowCausalDelta
{
		quint64                                        expectedRuntimeId{0};
		std::optional<int>                             width;
		std::optional<int>                             height;
		std::optional<int>                             position;
		std::optional<int>                             flags;
		std::optional<QColor>                          background;
		std::optional<bool>                            show;
		std::optional<QPoint>                          location;
		std::optional<int>                             zOrder;
		std::optional<QString>                         creatingPlugin;
		std::optional<QDateTime>                       installedAt;
		QVector<LuaCallbackMiniWindowResizeMutation>   resizes;
		QHash<QString, std::optional<MiniWindowFont>>  fonts;
		QHash<QString, std::optional<MiniWindowImage>> images;
		QHash<QString, MiniWindowHotspotMutation>      hotspots;
		QString                                        hotspotCallbackPlugin;
		quint64                                        outputHotspotSerialBefore{0};
		quint64                                        outputHotspotSerialAfter{0};
		LuaCallbackMiniWindowSnapshotChanges           snapshotChanges;
};

/**
 * @brief One accepted miniwindow operation replayed into causally later callback snapshots.
 */
struct LuaCallbackMiniWindowCausalMutation
{
		enum class Kind : quint8
		{
			Delta,
			Create,
			Remove,
			Replace
		};

		Kind                                kind{Kind::Delta};
		LuaCallbackMiniWindowCreateMutation create;
		LuaCallbackMiniWindowCausalDelta    delta;
		QSharedPointer<const MiniWindow>    replacement;
};

/** Applied miniwindow causal operations in runtime execution order. */
using LuaCallbackMiniWindowCausalMutations = QVector<QPair<QString, LuaCallbackMiniWindowCausalMutation>>;

/**
 * @brief Per-world runtime coordinator for connection, automation, and UI-facing state.
 *
 * Manages world options, telnet/MXP processing, plugin/Lua callbacks, logging, and
 * miniwindow/chat/database utility surfaces consumed by the rest of the client.
 *
 * Plugin ids become trimmed lowercase values at exactly two external boundaries: XML validation and the
 * argument decoder of an external API that accepts a plugin id. Runtime service methods consume canonical ids;
 * runtime-owned state and every internal transfer, journal, snapshot, ownership field, overlay, and cache key
 * copy that value unchanged. Internal code must neither normalize nor independently enforce a second spelling
 * policy, because either would duplicate the authoritative boundary policy and create drift.
 */
class WorldRuntime : public QObject
{
		Q_OBJECT
		friend class WorldView;
		class ChatConnection;
		friend class ChatConnection;
		friend class LuaCallbackRuntimeMutationAccess;
		friend class WorldCommandProcessor;
		friend class WorldCommandProcessorMutationAccess;
		friend class WorldRuntimeTestAccess;
		friend class tst_LuaCallbackEngine;
		friend class tst_WorldRuntime_PluginLifecycle;
		friend struct LuaDeferredRuntimeMutationBatchSequence;
		friend void QMudLuaDeferredRuntimeMutation::apply(QVector<LuaDeferredRuntimeMutationBatch> batches);
		friend void
		QMudLuaDeferredRuntimeMutation::applyLocallyOrQueue(QVector<LuaDeferredRuntimeMutationBatch> batches);

	public:
		/**
		 * @brief Returns the live native GMCP endpoint.
		 * @return Shared publication endpoint.
		 */
		std::shared_ptr<QMudGmcp::Publication> gmcpPublication() const;
		/**
		 * @brief Returns the configured native-mode preference.
		 * @return Whether the next connection uses native GMCP.
		 */
		bool                                   nativeGmcpConfigured() const;
		/**
		 * @brief Returns availability from the selected connection's native state.
		 * @return Whether native handling is selected for a live or restored connection.
		 */
		bool                                   nativeGmcpAvailable() const;

		/**
		 * @brief Returns native GMCP history.
		 * @return Records in receive/write order, with hourly eviction protecting the latest five.
		 */
		const QMudGmcp::History               &gmcpHistory() const;
		/**
		 * @brief Sends a validated native message through existing causal output.
		 * @param raw Unframed message.
		 * @param generation Session identity.
		 * @return Whether queued or sent.
		 */
		bool                                   sendGmcp(const QByteArray &raw, quint64 generation);
		/**
		 * @brief Sets an inheritable world-wide merge policy.
		 * @param name Package or message path whose descendants inherit this policy.
		 * @param mode Application mode.
		 * @param force Override server policy.
		 * @return Whether accepted.
		 */
		bool setGmcpMergePolicy(const QString &name, QMudGmcp::MergeMode mode, bool force = false);
		/**
		 * @brief Removes a persistent world override.
		 * @param name Package or message path.
		 * @return Whether accepted.
		 */
		bool clearGmcpMergePolicy(const QString &name);
		/**
		 * @brief Returns explicit persistent world overrides.
		 * @return Canonical paths mapped to mode and force.
		 */
		[[nodiscard]] const QMudGmcp::MergeOverrides &gmcpMergeOverrides() const;
		/**
		 * @brief Sets an owner's module registration, ignoring the native-owned merge capability.
		 * @param owner Script/plugin identity.
		 * @param module Module name.
		 * @param version Positive version, or zero to remove.
		 * @param engineInstance Immutable owning engine identity.
		 */
		void                     registerGmcpModule(const QString &owner, const QString &module, int version,
		                                            quint64 engineInstance = 0);
		/**
		 * @brief Releases stale module owners and advertises enabled owners' support while retaining disabled
		 * owners' registrations.
		 */
		void                     refreshGmcpModules();
		/**
		 * @brief Reads automatic Core preferences without changing the active handler mode.
		 * @return Validated Core settings with intervals in minutes.
		 */
		QMudGmcp::CoreOptions    gmcpCoreOptions() const;
		/**
		 * @brief Releases registrations after their Lua state is reset or detached.
		 * @param engineInstance Immutable engine identity.
		 */
		void                     releaseGmcpModules(quint64 engineInstance);
		/**
		 * @brief Serializes GMCP session data after frozen input has drained.
		 * @return Saved GMCP state, or empty for legacy handling.
		 */
		QByteArray               saveNativeGmcpState() const;
		/**
		 * @brief Captures incomplete Telnet input from the worker and runtime after reload draining.
		 * @return Serialized parser state, or empty when neither parser has incomplete input.
		 */
		[[nodiscard]] QByteArray saveTelnetInputState() const;
		/**
		 * @brief Publishes preserved native or legacy state before startup Lua runs.
		 * @param state Saved GMCP state, empty for legacy ownership.
		 * @return Whether the state was prepared successfully.
		 */
		bool                     prepareNativeGmcpRestore(const QByteArray &state);
		/**
		 * @brief Freezes reception and begins draining already received work for reload.
		 */
		void                     freezeForReload();
		/**
		 * @brief Checks reload preparation state.
		 * @return Whether new periodic work is paused for reload.
		 */
		bool                     reloadPreparing() const;
		/**
		 * @brief Checks complete input and causal callback delivery.
		 * @return Whether frozen work has completed.
		 */
		bool                     reloadDrained() const;
		/**
		 * @brief Checks execution frames that must unwind before reload preparation.
		 * @return Whether runtime execution is currently on the caller stack.
		 */
		bool                     reloadExecutionActive() const;
		/**
		 * @brief Flushes frozen transport output.
		 * @return Whether no writes remain buffered.
		 */
		bool                     flushForReload() const;
		/**
		 * @brief Resumes reception after an unsuccessful reload attempt.
		 */
		void                     resumeTransportAfterReload();

		static constexpr int     kAcceleratorFirstCommand = 12000;
		static constexpr int     kAcceleratorCount        = 1000;
		static constexpr int     kSameColour              = 65535;
		static constexpr int     kMaxSoundBuffers         = 10;
		/**
		 * @brief Output metrics reported by @ref windowOutputText.
		 */
		struct WindowOutputMetrics
		{
				int  left{-1};
				int  top{-1};
				int  right{-1};
				int  bottom{-1};
				int  width{0};
				int  height{0};
				int  lineCount{0};
				int  hotspotCount{0};
				bool hasOutput{false};
		};
		/**
		 * @brief Internal tagged result for the legacy WindowOutputText width/error integer domain.
		 *
		 * Pixel widths are unrestricted non-negative integers and can equal a positive scripting error
		 * code. Internal control flow must use @ref succeeded, never classify @ref legacyValue by number.
		 */
		struct WindowOutputTextRenderResult
		{
				int  legacyValue{0};
				bool succeeded{false};
				bool hotspotStateChanged{false};
				bool hotspotMembershipChanged{false};
				bool hotspotInteractionChanged{false};

				[[nodiscard]] static constexpr WindowOutputTextRenderResult
				success(const int width, const bool hotspotStateChanged = false,
				        const bool hotspotMembershipChanged  = false,
				        const bool hotspotInteractionChanged = false) noexcept
				{
					return {width, true, hotspotStateChanged, hotspotMembershipChanged,
					        hotspotInteractionChanged};
				}
				[[nodiscard]] static constexpr WindowOutputTextRenderResult failure(const int error) noexcept
				{
					return {error, false};
				}
		};

		enum ActionSource : unsigned short
		{
			eDontChangeAction    = 999,
			eUnknownActionSource = 0,
			eUserTyping          = 1,
			eUserMacro           = 2,
			eUserKeypad          = 3,
			eUserAccelerator     = 4,
			eUserMenuAction      = 5,
			eTriggerFired        = 6,
			eTimerFired          = 7,
			eInputFromServer     = 8,
			eWorldAction         = 9,
			eLuaSandbox          = 10,
			eHotspotCallback     = 11
		};

		/**
		 * @brief Returns whether an action source represents direct user command input.
		 * @param source Action source value to classify.
		 * @return `true` for typing, macro, keypad, accelerator, and menu-command sources.
		 */
		[[nodiscard]] static constexpr bool isInteractiveActionSource(const unsigned short source) noexcept
		{
			return source == eUserTyping || source == eUserMacro || source == eUserKeypad ||
			       source == eUserAccelerator || source == eUserMenuAction;
		}

		/**
		 * @brief Creates runtime container for a world session.
		 * @param parent Optional Qt parent object.
		 */
		explicit WorldRuntime(QObject *parent = nullptr);
		/**
		 * @brief Destroys runtime and releases world-scoped resources.
		 */
		~WorldRuntime() override;
		/**
		 * @brief Returns the process-local order in which this world runtime was opened.
		 * @return Monotonically increasing runtime-open sequence.
		 */
		[[nodiscard]] quint64                       openSequence() const noexcept;

		/**
		 * @brief Initializes runtime state from loaded world document.
		 * @param doc Loaded world document used as source state.
		 */
		void                                        applyFromDocument(const WorldDocument &doc);

		/**
		 * @brief World metadata and script-time accounting accessors.
		 */
		/**
		 * @brief Returns single-line world attribute map.
		 * @return Immutable map of single-line world attributes.
		 */
		[[nodiscard]] const QMap<QString, QString> &worldAttributes() const;
		/**
		 * @brief Returns multiline world attribute map.
		 * @return Immutable map of multiline world attributes.
		 */
		[[nodiscard]] const QMap<QString, QString> &worldMultilineAttributes() const;
		/**
		 * @brief Returns single-line world attribute value by key.
		 * @param key Attribute name.
		 * @return Attribute value or empty string when missing.
		 */
		[[nodiscard]] QString                       worldAttributeValue(const QString &key) const;
		/**
		 * @brief Returns multiline world attribute value by key.
		 * @param key Attribute name.
		 * @return Attribute value or empty string when missing.
		 */
		[[nodiscard]] QString                       worldMultilineAttributeValue(const QString &key) const;
		/**
		 * @brief Normalizes a single-line world attribute exactly as runtime storage does.
		 * @param key Attribute name.
		 * @param value Candidate attribute value.
		 * @return Value that setWorldAttribute stores.
		 */
		[[nodiscard]] static QString normalizeWorldAttributeValue(const QString &key, const QString &value);
		/**
		 * @brief Sets single-line world attribute value by key.
		 * @param key Attribute name.
		 * @param value Attribute value.
		 */
		void                         setWorldAttribute(const QString &key, const QString &value);
		/**
		 * @brief Validates, stores, and applies one numeric world option.
		 * @param option Canonical option-table entry.
		 * @param value Public scripting value before any storage conversion.
		 * @return Scripting error code.
		 */
		int                          setOptionItem(const WorldNumericOption &option, long long value);
		/**
		 * @brief Sets multiline world attribute value by key.
		 * @param key Attribute name.
		 * @param value Attribute value.
		 */
		void                         setWorldMultilineAttribute(const QString &key, const QString &value);
		/**
		 * @brief Returns parsed world file format version.
		 * @return Parsed world file version number.
		 */
		[[nodiscard]] int            worldFileVersion() const;
		/**
		 * @brief Returns persisted QMud version string from file.
		 * @return Persisted client version string from world file.
		 */
		[[nodiscard]] QString        qmudVersion() const;
		/**
		 * @brief Returns persisted save timestamp from world file.
		 * @return World file save timestamp.
		 */
		[[nodiscard]] QDateTime      dateSaved() const;
		/**
		 * @brief Atomically adds a script execution time sample in nanoseconds.
		 * @param nanos Duration sample in nanoseconds.
		 */
		void                         addScriptTime(qint64 nanos) noexcept;
		/**
		 * @brief Atomically reads cumulative script time in seconds.
		 * @return Total script time in seconds.
		 */
		[[nodiscard]] double         scriptTimeSeconds() const noexcept;

		/**
		 * @brief Live trigger state including runtime counters and last-match metadata.
		 */
		struct Trigger
		{
				QMap<QString, QString> attributes;
				QMap<QString, QString> children;
				bool                   included{false};
				int                    matched{0};
				int                    invocationCount{0};
				int                    matchCount{0};
				int                    matchAttempts{0};
				qint64                 executionTimeNs{0};
				QString                lastMatchTarget;
				QStringList            lastMatchWildcards;
				QDateTime              lastMatched;
				quint64                runtimeId{0};
				/** Runtime-owned generation-checked location handle; never serialized. */
				quint64                runtimeLocationHandle{0};
				int                    executingScriptDepth{0};
				bool                   executingScript{false};

				/**
				 * @brief Returns cumulative regular-expression execution time in seconds.
				 * @return Accumulated match execution time.
				 */
				[[nodiscard]] double   executionTimeSeconds() const noexcept
				{
					return static_cast<double>(executionTimeNs) / 1'000'000'000.0;
				}
		};
		/**
		 * @brief Live alias state including runtime counters and last-match metadata.
		 */
		struct Alias
		{
				QMap<QString, QString> attributes;
				QMap<QString, QString> children;
				bool                   included{false};
				int                    matched{0};
				int                    invocationCount{0};
				int                    matchCount{0};
				int                    matchAttempts{0};
				qint64                 executionTimeNs{0};
				QString                lastMatchTarget;
				QStringList            lastMatchWildcards;
				QDateTime              lastMatched;
				quint64                runtimeId{0};
				/** Runtime-owned generation-checked location handle; never serialized. */
				quint64                runtimeLocationHandle{0};
				int                    executingScriptDepth{0};
				bool                   executingScript{false};

				/**
				 * @brief Returns cumulative regular-expression execution time in seconds.
				 * @return Accumulated match execution time.
				 */
				[[nodiscard]] double   executionTimeSeconds() const noexcept
				{
					return static_cast<double>(executionTimeNs) / 1'000'000'000.0;
				}
		};
		/**
		 * @brief Live timer state including scheduling and invocation metadata.
		 */
		struct Timer
		{
				QMap<QString, QString> attributes;
				QMap<QString, QString> children;
				bool                   included{false};
				QDateTime              lastFired;
				QDateTime              nextFireTime;
				int                    firedCount{0};
				int                    invocationCount{0};
				bool                   executingScript{false};
				quint64                runtimeId{0};
				/** Runtime-owned generation-checked location handle; never serialized. */
				quint64                runtimeLocationHandle{0};
				int                    executingScriptDepth{0};
		};
		/**
		 * @brief Macro definition payload loaded into runtime.
		 */
		struct Macro
		{
				QMap<QString, QString> attributes;
				QMap<QString, QString> children;
		};
		/**
		 * @brief Variable definition payload loaded into runtime.
		 */
		using Variable = QMudVariableMapUtils::Record;
		/**
		 * @brief Color-group customization payload loaded into runtime.
		 */
		struct Colour
		{
				QString                group;
				QMap<QString, QString> attributes;
		};
		/**
		 * @brief Keypad mapping payload loaded into runtime.
		 */
		struct Keypad
		{
				QMap<QString, QString> attributes;
				QString                content;
		};
		/**
		 * @brief Printing-style customization payload loaded into runtime.
		 */
		struct PrintingStyle
		{
				QString                group;
				QMap<QString, QString> attributes;
		};
		/**
		 * @brief Runtime plugin state including script VM, rule lists, and metadata.
		 */
		struct Plugin
		{
				QMap<QString, QString>                attributes;
				/** Runtime instance identity, independent of the serialized plugin UUID and Lua engine. */
				quint64                               runtimeInstanceId{0};
				/** Runtime-owned generation-checked location handle; never serialized. */
				quint64                               runtimeLocationHandle{0};
				QString                               description;
				QString                               script;
				QString                               source;
				QString                               directory;
				QString                               callingPluginId;
				bool                                  enabled{true};
				bool                                  disableAfterInstall{false};
				bool                                  global{false};
				bool                                  saveState{false};
				bool                                  savingStateNow{false};
				bool                                  installPending{false};
				bool                                  nativeShim{false};
				QString                               nativeShimMarker;
				/** Effective per-world dispatch sequence; plugin-declared metadata remains in attributes. */
				int                                   sequence{QMudPluginSequence::kDefault};
				/** Explicit world override for the effective sequence, absent when metadata supplies it. */
				std::optional<int>                    dispatchSequenceOverride;
				/** Last execution-eligibility transition used by in-flight callback recipient views. */
				quint64                               callbackEligibilityRevision{0};
				double                                version{0.0};
				double                                requiredVersion{0.0};
				QDateTime                             dateWritten;
				QDateTime                             dateModified;
				QDateTime                             dateInstalled;
				QSharedPointer<LuaCallbackEngine>     lua;
				QList<Trigger>                        triggers;
				QList<Alias>                          aliases;
				QList<Timer>                          timers;
				QMap<QString, QStringList>            triggerWildcards;
				QMap<QString, QMap<QString, QString>> triggerNamedWildcards;
				QMap<QString, QStringList>            aliasWildcards;
				QMap<QString, QMap<QString, QString>> aliasNamedWildcards;
				QMudVariableMapUtils::Store           variables;
				bool                                  asyncResultFilterAll{true};
				QSet<QString>                         asyncResultFilterApis;
		};
		/**
		 * @brief Generic key/value array entry used by scripting APIs.
		 */
		struct ArrayEntry
		{
				QMap<QString, QString> values;
				quint64                runtimeId{0};
		};
		/**
		 * @brief Runtime database handle and prepared-statement execution state.
		 */
		struct DatabaseEntry
		{
				QString                   diskName;
				QString                   connectionName;
				QSqlDatabase              db;
				QSharedPointer<QSqlQuery> stmt;
				bool                      stmtPrepared{false};
				bool                      stmtExecuted{false};
				bool                      validRow{false};
				int                       columns{0};
				int                       lastError{SQLITE_OK};
				QString                   lastErrorMessage;
				int                       totalChanges{0};
				int                       changes{0};
				QString                   lastInsertRowid;
				QStringList               columnNames;
		};
		/**
		 * @brief Include metadata loaded from world/plugin configuration.
		 */
		struct Include
		{
				QMap<QString, QString> attributes;
		};
		enum LineFlag
		{
			// Mirrors legacy CLine flag bits where applicable, with an extra output marker bit.
			LineNote           = 0x01, // COMMENT
			LineInput          = 0x02, // USER_INPUT
			LineLog            = 0x04, // LOG_LINE
			LineBookmark       = 0x08, // BOOKMARK
			LineHorizontalRule = 0x10, // HORIZ_RULE
			LineOutput         = 0x20, // Qt-only marker for server output flow control
			LineHidden         = 0x40  // Hidden anchor line used while omitted trigger output is pending
		};
		enum ActionType
		{
			ActionNone      = 0,
			ActionSend      = 1,
			ActionHyperlink = 2,
			ActionPrompt    = 3
		};
		enum ConnectPhase
		{
			eConnectNotConnected           = 0,
			eConnectMudNameLookup          = 1,
			eConnectProxyNameLookup        = 2,
			eConnectConnectingToMud        = 3,
			eConnectConnectingToProxy      = 4,
			eConnectAwaitingProxyResponse1 = 5,
			eConnectAwaitingProxyResponse2 = 6,
			eConnectAwaitingProxyResponse3 = 7,
			eConnectConnectedToMud         = 8,
			eConnectDisconnecting          = 9
		};
		using ReloadMccpDisableStatus = ::ReloadMccpDisableStatus;
		/**
		 * @brief Command mapping entry used by accelerator command routing.
		 */
		struct AcceleratorEntry
		{
				QString text;
				int     sendTo{0};
				QString pluginId;
		};
		enum StopTriggerEvaluation
		{
			KeepEvaluating      = 0,
			StopCurrentSequence = 1,
			StopAllSequences    = 2
		};
		/**
		 * @brief Styled segment metadata for rendered output text.
		 */
		struct StyleSpan
		{
				int                length{0};
				QColor             fore;
				QColor             back;
				bool               bold{false};
				bool               underline{false};
				bool               italic{false};
				bool               blink{false};
				bool               strike{false};
				bool               inverse{false};
				bool               changed{false};
				int                actionType{ActionNone};
				QString            action;
				QString            hint;
				QString            variable;
				bool               startTag{false};

				bool               operator==(const StyleSpan &) const = default;
				/**
				 * @brief Compares style attributes while ignoring run length.
				 * @param other Span to compare with this span.
				 * @return `true` when both spans can be merged without changing presentation or actions.
				 */
				[[nodiscard]] bool hasSameStyleAttributes(const StyleSpan &other) const
				{
					if (length == other.length)
						return *this == other;
					StyleSpan normalizedOther = other;
					normalizedOther.length    = length;
					return *this == normalizedOther;
				}
		};
		/**
		 * @brief Incremental ANSI rendering state carried across parsed text chunks.
		 */
		struct AnsiRenderState
		{
				bool    bold{false};
				bool    underline{false};
				bool    italic{false};
				bool    blink{false};
				bool    inverse{false};
				bool    strike{false};
				bool    monospace{false};
				QString fore;
				QString back;
				int     foregroundAnsiIndex{-1};
				bool    foregroundAnsiBright{false};
				int     actionType{ActionNone};
				QString action;
				QString hint;
				QString variable;
				bool    startTag{false};

				/**
				 * @brief Compares every persisted ANSI rendering attribute.
				 * @param other Rendering state to compare with this state.
				 * @return `true` when both states describe the same active output style.
				 */
				bool    operator==(const AnsiRenderState &other) const = default;
		};
		/**
		 * @brief Incremental MXP style state carried across packet boundaries.
		 */
		struct MxpStyleState
		{
				bool    bold{false};
				bool    underline{false};
				bool    italic{false};
				bool    blink{false};
				bool    strike{false};
				bool    monospace{false};
				bool    inverse{false};
				QString fore;
				QString back;
				int     foregroundAnsiIndex{-1};
				bool    foregroundAnsiBright{false};
				int     actionType{ActionNone};
				QString action;
				QString hint;
				QString variable;
				bool    startTag{false};
		};
		/**
		 * @brief MXP style stack frame used while tags open and close.
		 */
		struct MxpStyleFrame
		{
				QByteArray    tag;
				MxpStyleState state;
				MxpStyleState actionState;
				int           actionTextLineNumber{-1};
				int           actionTextStartColumn{0};
				qint64        actionTextRuntimeLineNumber{-1};
				quint64       actionTextPartialLineRevision{0};
		};
		/**
		 * @brief World configuration needed to parse one standalone `WindowOutputText` value.
		 */
		struct WindowOutputTextRenderContext
		{
				QVector<QColor>        normalAnsi;
				QVector<QColor>        boldAnsi;
				QVector<QColor>        customText;
				QVector<QColor>        customBack;
				QMap<QString, QString> worldAttributes;
				std::function<bool(const QByteArray &, TelnetProcessor::CustomElementInfo &)>
				                                                      customElementResolver;
				std::function<bool(const QByteArray &, QByteArray &)> entityResolver;
		};
		/**
		 * @brief One output buffer line with text, style spans, and timing metadata.
		 */
		struct LineEntry
		{
				QString            text;
				int                flags{0};
				bool               hardReturn{true};
				/**
				 * @brief Marks a reserved incoming row until its line processing ends.
				 */
				bool               incomingPresentationPending{false};
				QVector<StyleSpan> spans;
				QDateTime          time;
				qint64             lineNumber{0};
				double             ticks{0.0};
				double             elapsed{0.0};
		};
		/**
		 * @brief Stable identity for one Lua-visible output line across deferred callback playback.
		 */
		struct LuaCallbackLineIdentity
		{
				int    preferredBufferIndex; ///< One-based position captured with the line.
				qint64 absoluteLineNumber;   ///< Stable `LineEntry::lineNumber` value.
				bool   capturedCurrentLine;  ///< Identity began as the non-stored current line.
				LuaCallbackDeferredLineIdentity
				    deferredLineIdentity; ///< Runtime-published identity for callback-created output.

				/**
				 * @brief Constructs an optional stable callback line identity.
				 * @param preferredIndex One-based position captured with the line.
				 * @param absoluteNumber Stable `LineEntry::lineNumber` value.
				 * @param currentLine Whether the captured entry was the non-stored current line.
				 * @param deferredIdentity Shared identity published when deferred output commits.
				 */
				LuaCallbackLineIdentity(const int preferredIndex = 0, const qint64 absoluteNumber = 0,
				                        const bool                      currentLine      = false,
				                        LuaCallbackDeferredLineIdentity deferredIdentity = {}) noexcept
				    : preferredBufferIndex(preferredIndex), absoluteLineNumber(absoluteNumber),
				      capturedCurrentLine(currentLine), deferredLineIdentity(std::move(deferredIdentity))
				{
				}

				/**
				 * @brief Returns the committed absolute line number currently represented by this identity.
				 * @return Published callback-output identity when available, otherwise the captured line number.
				 */
				[[nodiscard]] qint64 resolvedAbsoluteLineNumber() const noexcept
				{
					if (deferredLineIdentity.isValid())
						return deferredLineIdentity.state->resolve(deferredLineIdentity.identity);
					return absoluteLineNumber;
				}

				/**
				 * @brief Returns whether this identity can resolve a callback-visible line.
				 * @return `true` when a position and captured or deferred absolute identity are present.
				 */
				[[nodiscard]] bool isValid() const
				{
					return preferredBufferIndex > 0 &&
					       (absoluteLineNumber > 0 || deferredLineIdentity.isValid());
				}
		};
		/**
		 * @brief Stable source and result identities shared by one deferred callback output mutation.
		 */
		struct LuaCallbackOutputIdentity
		{
				/**
				 * @brief Creates an empty callback-output identity.
				 */
				LuaCallbackOutputIdentity() noexcept
				    : expectsAnchorReplacement(false), fillsCurrentLine(false)
				{
				}

				LuaCallbackLineIdentity bookmarkTransferSource; ///< Bookmark source consumed by output.
				LuaCallbackDeferredLineIdentity producedLine;   ///< First physical line committed by output.
				LuaCallbackDeferredLineIdentity
				    resultingCurrentLine; ///< Current line after output completes.
				std::shared_ptr<LuaCallbackDeferredLineIdentityState>
				     lineIdentityState;        ///< Shared canonical-versus-provisional layout state.
				bool expectsAnchorReplacement; ///< Whether the callback overlay replaced an anchored line.
				bool fillsCurrentLine;         ///< Whether this output consumes the callback's current line.
		};
		/**
		 * @brief One exact structural edit to the physical output buffer.
		 *
		 * Coordinates describe the buffer immediately before this edit. A sequence
		 * therefore maps pending presentation ranges through the same mutations that
		 * produced the runtime's final buffer state.
		 */
		struct OutputBufferEdit
		{
				int index{0};         ///< Zero-based pre-edit insertion/removal index.
				int removedCount{0};  ///< Number of entries removed at @ref index.
				int insertedCount{0}; ///< Number of entries inserted at @ref index.
		};
		/**
		 * @brief One allocation-free common-case output presentation mutation.
		 *
		 * Immediate mutations use the fixed edit storage. Batched mutations reuse
		 * the batch's existing edit vector and allocate only when more than two
		 * structural edits must be retained.
		 */
		struct OutputPresentationMutation
		{
				enum class Kind : quint8
				{
					LineChanged,
					RangeChanged,
					LinesAppended,
					RangeChangedAndLinesAppended,
					Rebuild,
					Clear,
				};

				Kind                                            kind{Kind::LineChanged};
				quint64                                         sequence{0};
				int                                             firstChangedIndex{-1};
				int                                             lastChangedIndexExclusive{-1};
				int                                             firstAppendedIndex{-1};
				int                                             lastAppendedIndexExclusive{-1};
				int                                             removedHeadCount{0};
				std::array<OutputBufferEdit, 2>                 fixedStructuralEdits{};
				quint8                                          fixedStructuralEditCount{0};
				QVector<OutputBufferEdit>                       structuralEditStorage;

				/**
				 * @brief Returns the ordered structural edits carried by this mutation.
				 * @return View over fixed or batch-owned edit storage.
				 */
				[[nodiscard]] std::span<const OutputBufferEdit> structuralEdits() const noexcept
				{
					if (!structuralEditStorage.isEmpty())
					{
						return {structuralEditStorage.constData(),
						        static_cast<std::size_t>(structuralEditStorage.size())};
					}
					return {fixedStructuralEdits.data(), fixedStructuralEditCount};
				}
		};
		/**
		 * @brief Maps an exact half-open output-buffer range through ordered structural edits.
		 * @param firstIndex In/out zero-based inclusive range start.
		 * @param lastIndexExclusive In/out zero-based exclusive range end.
		 * @param structuralEdits Ordered edits whose coordinates describe each preceding state.
		 * @return `true` when the input range and every edit are structurally valid.
		 */
		[[nodiscard]] static bool
		transformOutputBufferRange(int &firstIndex, int &lastIndexExclusive,
		                           std::span<const OutputBufferEdit> structuralEdits);
		/**
		 * @brief Shallow session-state output snapshot with one transient line optionally excluded.
		 */
		struct SessionStateOutputSnapshot
		{
				IndexedRingBuffer<LineEntry> lines;
				int                          excludedLineIndex{-1};
				qint64                       excludedLineNumber{0};
		};
		/**
		 * @brief Rectangle/border/fill settings used by text-rectangle rendering APIs.
		 */
		struct TextRectangleSettings
		{
				int left{0};
				int top{0};
				int right{0};
				int bottom{0};
				int borderOffset{0};
				int borderColour{0};
				int borderWidth{0};
				int outsideFillColour{0};
				int outsideFillStyle{0};
		};
		/**
		 * @brief UDP listener registration owned by runtime/plugin callback plumbing.
		 */
		struct UdpListener
		{
				QUdpSocket *socket{nullptr};
				QString     pluginId;
				QString     script;
				QString     bindAddress;
		};
		/**
		 * @brief Per-runtime sound backend replacement used by tests.
		 *
		 * The replacement lives at the WorldRuntime boundary so every sound caller exercises the same
		 * production routing without requiring a platform audio service.
		 */
		struct TestSoundBackend
		{
				std::function<int(int, const QString &, bool, double, double)> play;
				std::function<void(const QMudNativeSoundRequest &)>            nativeSound;
				std::function<int()>                                           automaticBuffer;
				std::function<int(int)>                                        stop;
				std::function<int(int)>                                        status;
				std::function<bool(int)>                                       reusable;
				std::function<int(const QString &, quint64)>                   reserve;
				std::function<void(int, quint64)>                              confirm;
				std::function<int(int, quint64, QMudSoundAttribute, double, std::chrono::milliseconds, bool,
				                  QMudSoundAttributeTarget)>
				                           attribute;
				std::function<double(int)> volume;
		};
		/**
		 * @brief Owner metadata produced while resolving a stable rule location.
		 */
		struct RuleRuntimeLocationResolution
		{
				quint64 ownerRuntimeLocationHandle{0};
				Plugin *plugin{nullptr};
		};

		/**
		 * @brief Rule/list collections and mutable access helpers.
		 */
		/**
		 * @brief Returns trigger list.
		 * @return Immutable trigger list.
		 */
		[[nodiscard]] const QList<Trigger> &triggers() const;
		/**
		 * @brief Allocates a process-wide stable identity for a rule created off the runtime thread.
		 * @return Nonzero stable runtime identity.
		 */
		static quint64                      allocateRuleRuntimeId();
		/**
		 * @brief Ensures one trigger has a unique runtime identity.
		 * @param trigger Trigger owned by this runtime.
		 * @return Stable nonzero runtime identity.
		 */
		quint64                             ensureRuleRuntimeId(Trigger &trigger);
		/**
		 * @brief Ensures every world trigger has a unique runtime identity.
		 */
		void                                ensureWorldTriggerRuntimeIds();
		/**
		 * @brief Ensures every world and plugin trigger has a unique runtime identity.
		 */
		void                                ensureAllTriggerRuntimeIds();
		/**
		 * @brief Returns current trigger rule generation for processor caches.
		 * @return Monotonic generation incremented when trigger definitions change.
		 */
		[[nodiscard]] quint64               triggerRuleGeneration() const;
		/**
		 * @brief Resolves one live trigger by stable runtime identity.
		 * @param runtimeLocationHandle Generation-checked trigger location.
		 * @param runtimeId Stable trigger identity.
		 * @param indexHint Previously observed list index.
		 * @param resolvedIndex Receives the current list index when resolution succeeds, if non-null.
		 * @param resolution Receives owner metadata when resolution succeeds, if non-null.
		 * @return Mutable live trigger, or `nullptr` when the identity is no longer present.
		 */
		[[nodiscard]] Trigger *triggerForRuntimeLocation(quint64 runtimeLocationHandle, quint64 runtimeId,
		                                                 int indexHint = -1, int *resolvedIndex = nullptr,
		                                                 RuleRuntimeLocationResolution *resolution = nullptr);
		/**
		 * @brief Replaces trigger list.
		 * @param triggers New trigger list.
		 */
		void                   setTriggers(const QList<Trigger> &triggers);
		/**
		 * @brief Marks trigger collection as modified.
		 */
		void                   markTriggersChanged();
		/**
		 * @brief Publishes trigger execution/statistics state without treating it as a definition edit.
		 * @param pluginId Owning plugin id, or empty for world triggers.
		 */
		void                   markTriggerRuntimeStateChanged(const QString &pluginId = {});
		/**
		 * @brief Publishes one trigger runtime-state mutation.
		 * @param pluginId Owning plugin id, or empty for world triggers.
		 * @param runtimeLocationHandle Generation-checked trigger location.
		 * @param runtimeId Stable trigger identity.
		 * @param indexHint Current list index, validated against runtimeId before use.
		 * @param parts Independently stored snapshot portions changed by the mutation.
		 */
		void markTriggerRuntimeStateChanged(const QString &pluginId, quint64 runtimeLocationHandle,
		                                    quint64 runtimeId, int indexHint,
		                                    LuaCallbackRuleSnapshotParts parts);
		/**
		 * @brief Publishes a batch of trigger runtime-state mutations for one owner.
		 * @param pluginId Owning plugin id, or empty for world triggers.
		 * @param changes Generation-checked triggers and their independently changed snapshot portions.
		 */
		void markTriggerRuntimeStatesChanged(const QString                                &pluginId,
		                                     const QVector<LuaCallbackRuleSnapshotChange> &changes);
		/**
		 * @brief Marks trigger evaluation rules as changed without changing save state.
		 */
		void markTriggerRulesChanged();
		/**
		 * @brief Commits a plugin trigger mutation to rule generations and the stable callback snapshot.
		 * @param pluginId Owning plugin id.
		 */
		void markPluginTriggersChanged(const QString &pluginId);
		/**
		 * @brief Returns alias list.
		 * @return Immutable alias list.
		 */
		[[nodiscard]] const QList<Alias> &aliases() const;
		/**
		 * @brief Ensures one alias has a unique runtime identity.
		 * @param alias Alias owned by this runtime.
		 * @return Stable nonzero runtime identity.
		 */
		quint64                           ensureRuleRuntimeId(Alias &alias) const;
		/**
		 * @brief Ensures every world alias has a unique runtime identity.
		 */
		void                              ensureWorldAliasRuntimeIds();
		/**
		 * @brief Ensures every world and plugin alias has a unique runtime identity.
		 */
		void                              ensureAllAliasRuntimeIds();
		/**
		 * @brief Returns current alias rule generation for processor caches.
		 * @return Monotonic generation incremented when alias definitions change.
		 */
		[[nodiscard]] quint64             aliasRuleGeneration() const;
		/**
		 * @brief Resolves one live alias by stable runtime identity.
		 * @param runtimeLocationHandle Generation-checked alias location.
		 * @param runtimeId Stable alias identity.
		 * @param indexHint Previously observed list index.
		 * @param resolvedIndex Receives the current list index when resolution succeeds, if non-null.
		 * @param resolution Receives owner metadata when resolution succeeds, if non-null.
		 * @return Mutable live alias, or `nullptr` when the identity is no longer present.
		 */
		[[nodiscard]] Alias *aliasForRuntimeLocation(quint64 runtimeLocationHandle, quint64 runtimeId,
		                                             int indexHint = -1, int *resolvedIndex = nullptr,
		                                             RuleRuntimeLocationResolution *resolution = nullptr);
		/**
		 * @brief Replaces alias list.
		 * @param aliases New alias list.
		 */
		void                 setAliases(const QList<Alias> &aliases);
		/**
		 * @brief Marks alias collection as modified.
		 */
		void                 markAliasesChanged();
		/**
		 * @brief Publishes alias execution/statistics state without treating it as a definition edit.
		 * @param pluginId Owning plugin id, or empty for world aliases.
		 */
		void                 markAliasRuntimeStateChanged(const QString &pluginId = {});
		/**
		 * @brief Marks alias evaluation rules as changed without changing save state.
		 */
		void                 markAliasRulesChanged();
		/**
		 * @brief Marks alias list structure as changed (insert/remove/reorder).
		 */
		void                 noteAliasStructureMutation();
		/**
		 * @brief Commits one alias runtime-state mutation to the stable callback snapshot.
		 * @param pluginId Owning plugin id, or empty for world aliases.
		 * @param runtimeLocationHandle Generation-checked alias location.
		 * @param runtimeId Stable identity of the changed alias.
		 * @param indexHint Current list index, validated against runtimeId before use.
		 * @param parts Independently stored snapshot portions changed by the mutation.
		 */
		void markAliasRuntimeStateChanged(const QString &pluginId, quint64 runtimeLocationHandle,
		                                  quint64 runtimeId, int indexHint,
		                                  LuaCallbackRuleSnapshotParts parts);
		/**
		 * @brief Publishes a batch of alias runtime-state mutations for one owner.
		 * @param pluginId Owning plugin id, or empty for world aliases.
		 * @param changes Generation-checked aliases and their independently changed snapshot portions.
		 */
		void markAliasRuntimeStatesChanged(const QString                                &pluginId,
		                                   const QVector<LuaCallbackRuleSnapshotChange> &changes);
		/**
		 * @brief Commits a plugin alias mutation to the stable callback snapshot.
		 * @param pluginId Owning plugin id.
		 */
		void markPluginAliasesChanged(const QString &pluginId);
		/**
		 * @brief Returns timer list.
		 * @return Immutable timer list.
		 */
		[[nodiscard]] const QList<Timer> &timers() const;
		/**
		 * @brief Ensures one timer has a unique runtime identity.
		 * @param timer Timer owned by this runtime.
		 * @return Stable nonzero runtime identity.
		 */
		quint64                           ensureRuleRuntimeId(Timer &timer) const;
		/**
		 * @brief Ensures every world timer has a unique runtime identity.
		 */
		void                              ensureWorldTimerRuntimeIds();
		/**
		 * @brief Ensures every world and plugin timer has a unique runtime identity.
		 */
		void                              ensureAllTimerRuntimeIds();
		/**
		 * @brief Resolves one live timer by stable runtime identity.
		 * @param runtimeLocationHandle Generation-checked timer location.
		 * @param runtimeId Stable timer identity.
		 * @param indexHint Previously observed list index.
		 * @param resolvedIndex Receives the current list index when resolution succeeds, if non-null.
		 * @param resolution Receives owner metadata when resolution succeeds, if non-null.
		 * @return Mutable live timer, or `nullptr` when the identity is no longer present.
		 */
		[[nodiscard]] Timer *timerForRuntimeLocation(quint64 runtimeLocationHandle, quint64 runtimeId,
		                                             int indexHint = -1, int *resolvedIndex = nullptr,
		                                             RuleRuntimeLocationResolution *resolution = nullptr);
		/**
		 * @brief Replaces timer list.
		 * @param timers New timer list.
		 */
		void                 setTimers(const QList<Timer> &timers);
		/**
		 * @brief Marks timer collection as modified.
		 */
		void                 markTimersChanged();
		/**
		 * @brief Publishes timer firing/execution state without treating it as a definition edit.
		 * @param pluginId Owning plugin id, or empty for world timers.
		 */
		void                 markTimerRuntimeStateChanged(const QString &pluginId = {});
		/**
		 * @brief Commits one timer runtime-state mutation to the stable callback snapshot.
		 * @param pluginId Owning plugin id, or empty for world timers.
		 * @param runtimeLocationHandle Generation-checked timer location.
		 * @param runtimeId Stable identity of the changed timer.
		 * @param indexHint Current list index, validated against runtimeId before use.
		 * @param parts Independently stored snapshot portions changed by the mutation.
		 */
		void markTimerRuntimeStateChanged(const QString &pluginId, quint64 runtimeLocationHandle,
		                                  quint64 runtimeId, int indexHint,
		                                  LuaCallbackRuleSnapshotParts parts);
		/**
		 * @brief Publishes a batch of timer runtime-state mutations for one owner.
		 * @param pluginId Owning plugin id, or empty for world timers.
		 * @param changes Generation-checked timers and their independently changed snapshot portions.
		 */
		void markTimerRuntimeStatesChanged(const QString                                &pluginId,
		                                   const QVector<LuaCallbackRuleSnapshotChange> &changes);
		/**
		 * @brief Commits a plugin timer mutation to the stable callback snapshot.
		 * @param pluginId Owning plugin id.
		 */
		void markPluginTimersChanged(const QString &pluginId);
		/**
		 * @brief Returns serial that increments on timer list structure mutations.
		 * @return Monotonic timer-list structure mutation serial.
		 */
		[[nodiscard]] quint64                                  timerStructureMutationSerial() const;
		/**
		 * @brief Marks timer list structure as changed (insert/remove/reorder).
		 */
		void                                                   noteTimerStructureMutation();
		/**
		 * @brief Begins coalescing stable callback-snapshot patches for one owner-thread mutation batch.
		 */
		void                                                   beginLuaCallbackSnapshotMutationBatch() const;
		/**
		 * @brief Applies coalesced stable callback-snapshot patches at the outer mutation boundary.
		 */
		void                                                   endLuaCallbackSnapshotMutationBatch() const;
		/**
		 * @brief Returns macro list.
		 * @return Immutable macro list.
		 */
		[[nodiscard]] const QList<Macro>                      &macros() const;
		/**
		 * @brief Replaces macro list.
		 * @param macros New macro list.
		 */
		void                                                   setMacros(const QList<Macro> &macros);
		/**
		 * @brief Returns the immutable canonical variable records.
		 * @return Immutable variable hash.
		 */
		[[nodiscard]] const QMudVariableMapUtils::VariableMap &variables() const;
		/**
		 * @brief Finds variable by name.
		 * @param name Boundary-normalized name; raw QString inputs normalize once on conversion.
		 * @param value Output value when found.
		 * @return `true` when variable exists.
		 */
		bool                      findVariable(const QMudVariableMapUtils::Name &name, QString &value) const;
		/**
		 * @brief Returns variable names in unspecified order.
		 * @return Variable names.
		 */
		[[nodiscard]] QStringList variableList() const;
		/**
		 * @brief Builds a name/value snapshot of world variables.
		 * @return Variable map keyed by variable name.
		 */
		[[nodiscard]] QMudVariableMapUtils::VariableMap variableSnapshot() const;
		/**
		 * @brief Sets or creates variable value.
		 * @param name Boundary-normalized name; raw QString inputs normalize once on conversion.
		 * @param value Variable value.
		 */
		void               setVariable(const QMudVariableMapUtils::Name &name, const QString &value);
		/**
		 * @brief Normalizes and replaces variable records from parsed or editor input.
		 * @param variables Incoming records; the last named entry for each canonical key wins.
		 */
		void               setVariables(const QList<Variable> &variables);
		/**
		 * @brief Replaces canonical world variable records from an owning hash.
		 * @param variables Validated canonical records to adopt.
		 */
		void               setVariables(const QMudVariableMapUtils::VariableMap &variables);

		/**
		 * @brief Lua-style associative array APIs.
		 */
		/**
		 * @brief Creates a named associative array.
		 * @param name Array name.
		 * @return Error/status code.
		 */
		int                arrayCreate(const QString &name);
		/**
		 * @brief Deletes named associative array.
		 * @param name Array name.
		 * @return Error/status code.
		 */
		int                arrayDelete(const QString &name);
		/**
		 * @brief Clears all key/value pairs in array.
		 * @param name Array name.
		 * @return Error/status code.
		 */
		int                arrayClear(const QString &name);
		/**
		 * @brief Returns true when named array exists.
		 * @param name Array name.
		 * @return `true` when the array exists.
		 */
		[[nodiscard]] bool arrayExists(const QString &name) const;
		/**
		 * @brief Returns number of named arrays.
		 * @return Total array count.
		 */
		[[nodiscard]] int  arrayCount() const;
		/**
		 * @brief Returns key/value count for named array.
		 * @param name Array name.
		 * @return Number of entries in the array.
		 */
		[[nodiscard]] int  arraySize(const QString &name) const;
		/**
		 * @brief Returns true when key exists in named array.
		 * @param name Array name.
		 * @param key Entry key.
		 * @return `true` when the key exists.
		 */
		[[nodiscard]] bool arrayKeyExists(const QString &name, const QString &key) const;
		/**
		 * @brief Captures one array and its runtime identity atomically on the owner thread.
		 * @param name Array name.
		 * @param values Output values when found.
		 * @param runtimeId Output runtime identity when found.
		 * @return `true` when the named array exists.
		 */
		bool arraySnapshot(const QString &name, QMap<QString, QString> &values, quint64 &runtimeId) const;
		/**
		 * @brief Reads array value by key.
		 * @param name Array name.
		 * @param key Entry key.
		 * @param value Output value when found.
		 * @return `true` when key lookup succeeds.
		 */
		bool arrayGet(const QString &name, const QString &key, QString &value) const;
		/**
		 * @brief Sets array key/value pair.
		 * @param name Array name.
		 * @param key Entry key.
		 * @param value Entry value.
		 * @return Error/status code.
		 */
		int  arraySet(const QString &name, const QString &key, const QString &value);
		/**
		 * @brief Removes single key from array.
		 * @param name Array name.
		 * @param key Entry key.
		 * @return Error/status code.
		 */
		int  arrayDeleteKey(const QString &name, const QString &key);
		/**
		 * @brief Returns first key in sorted order.
		 * @param name Array name.
		 * @param key Output key.
		 * @return `true` when at least one key exists.
		 */
		bool arrayFirstKey(const QString &name, QString &key) const;
		/**
		 * @brief Returns last key in sorted order.
		 * @param name Array name.
		 * @param key Output key.
		 * @return `true` when at least one key exists.
		 */
		bool arrayLastKey(const QString &name, QString &key) const;
		/**
		 * @brief Lists all associative array names.
		 * @return Array-name list.
		 */
		[[nodiscard]] QStringList arrayListAll() const;
		/**
		 * @brief Lists all keys for a named associative array.
		 * @param name Array name.
		 * @return Key list.
		 */
		[[nodiscard]] QStringList arrayListKeys(const QString &name) const;
		/**
		 * @brief Lists all values for a named associative array.
		 * @param name Array name.
		 * @return Value list.
		 */
		[[nodiscard]] QStringList arrayListValues(const QString &name) const;
		/**
		 * @brief Embedded SQLite wrapper APIs.
		 */
		/**
		 * @brief Opens named SQLite database connection.
		 * @param name Logical database handle name.
		 * @param filename Database file path.
		 * @param flags Open flags.
		 * @return SQLite-style status code.
		 */
		int                       databaseOpen(const QString &name, const QString &filename, int flags);
		/**
		 * @brief Closes named database connection.
		 * @param name Logical database handle name.
		 * @return SQLite-style status code.
		 */
		int                       databaseClose(const QString &name);
		/**
		 * @brief Prepares SQL statement for named database.
		 * @param name Logical database handle name.
		 * @param sql SQL text to prepare.
		 * @return SQLite-style status code.
		 */
		int                       databasePrepare(const QString &name, const QString &sql);
		/**
		 * @brief Finalizes prepared statement.
		 * @param name Logical database handle name.
		 * @return SQLite-style status code.
		 */
		int                       databaseFinalize(const QString &name);
		/**
		 * @brief Resets prepared statement cursor.
		 * @param name Logical database handle name.
		 * @return SQLite-style status code.
		 */
		int                       databaseReset(const QString &name);
		/**
		 * @brief Returns column count for prepared statement result.
		 * @param name Logical database handle name.
		 * @return Column count.
		 */
		[[nodiscard]] int         databaseColumns(const QString &name) const;
		/**
		 * @brief Steps prepared statement to next row.
		 * @param name Logical database handle name.
		 * @return SQLite-style step status code.
		 */
		int                       databaseStep(const QString &name);
		/**
		 * @brief Returns last error message for named database.
		 * @param name Logical database handle name.
		 * @return Last error message string.
		 */
		[[nodiscard]] QString     databaseError(const QString &name) const;
		/**
		 * @brief Returns result-column name by zero-based index.
		 * @param name Logical database handle name.
		 * @param column Zero-based column index.
		 * @return Column name.
		 */
		[[nodiscard]] QString     databaseColumnName(const QString &name, int column) const;
		/**
		 * @brief Returns result-column text value.
		 * @param name Logical database handle name.
		 * @param column Zero-based column index.
		 * @param ok Optional output success flag.
		 * @return Text value for the column.
		 */
		QString                   databaseColumnText(const QString &name, int column, bool *ok) const;
		/**
		 * @brief Returns result-column value as QVariant.
		 * @param name Logical database handle name.
		 * @param column Zero-based column index.
		 * @param value Output variant value.
		 * @return `true` when extraction succeeds.
		 */
		bool                      databaseColumnValue(const QString &name, int column, QVariant &value) const;
		/**
		 * @brief Returns SQLite column type code for result column.
		 * @param name Logical database handle name.
		 * @param column Zero-based column index.
		 * @return SQLite column type code.
		 */
		[[nodiscard]] int         databaseColumnType(const QString &name, int column) const;
		/**
		 * @brief Returns total row changes for database connection.
		 * @param name Logical database handle name.
		 * @return Total change count.
		 */
		[[nodiscard]] int         databaseTotalChanges(const QString &name) const;
		/**
		 * @brief Returns row changes from last statement execution.
		 * @param name Logical database handle name.
		 * @return Last statement change count.
		 */
		[[nodiscard]] int         databaseChanges(const QString &name) const;
		/**
		 * @brief Returns last inserted rowid as string.
		 * @param name Logical database handle name.
		 * @return Last insert rowid as text.
		 */
		[[nodiscard]] QString     databaseLastInsertRowid(const QString &name) const;
		/**
		 * @brief Lists open named database handles.
		 * @return List of open database names.
		 */
		[[nodiscard]] QStringList databaseList() const;
		/**
		 * @brief Returns database info value by info selector code.
		 * @param name Logical database handle name.
		 * @param infoType Info selector code.
		 * @return Requested info value.
		 */
		[[nodiscard]] QVariant    databaseInfo(const QString &name, int infoType) const;
		/**
		 * @brief Executes SQL text directly on named database.
		 * @param name Logical database handle name.
		 * @param sql SQL text to execute.
		 * @return SQLite-style status code.
		 */
		int                       databaseExec(const QString &name, const QString &sql);
		/**
		 * @brief Returns all column names for current prepared rowset.
		 * @param name Logical database handle name.
		 * @return Column-name list.
		 */
		[[nodiscard]] QStringList databaseColumnNames(const QString &name) const;
		/**
		 * @brief Returns all column values for current prepared row.
		 * @param name Logical database handle name.
		 * @param values Output values vector.
		 * @return `true` when extraction succeeds.
		 */
		bool                      databaseColumnValues(const QString &name, QVector<QVariant> &values) const;
		/**
		 * @brief Returns color-rule list.
		 * @return Immutable color-rule list.
		 */
		[[nodiscard]] const QList<Colour>        &colours() const;
		/**
		 * @brief Replaces color-rule list.
		 * @param colours New color-rule list.
		 */
		void                                      setColours(const QList<Colour> &colours);
		/**
		 * @brief Returns ANSI color entry for bold/normal table.
		 * @param bold Read from bold table when `true`, normal table otherwise.
		 * @param index ANSI color index.
		 * @return Color value for the requested entry.
		 */
		[[nodiscard]] QColor                      ansiColour(bool bold, int index) const;
		/**
		 * @brief Sets ANSI color entry.
		 * @param bold Write to bold table when `true`, normal table otherwise.
		 * @param index ANSI color index.
		 * @param color New color value.
		 */
		void                                      setAnsiColour(bool bold, int index, const QColor &color);
		/**
		 * @brief Returns keypad mapping entries.
		 * @return Immutable keypad entry list.
		 */
		[[nodiscard]] const QList<Keypad>        &keypadEntries() const;
		/**
		 * @brief Replaces keypad entry list.
		 * @param entries New keypad entry list.
		 */
		void                                      setKeypadEntries(const QList<Keypad> &entries);
		/**
		 * @brief Returns printing-style entries.
		 * @return Immutable printing-style list.
		 */
		[[nodiscard]] const QList<PrintingStyle> &printingStyles() const;
		/**
		 * @brief Replaces printing-style list.
		 * @param styles New printing-style list.
		 */
		void                                      setPrintingStyles(const QList<PrintingStyle> &styles);
		/**
		 * @brief Plugin lifecycle, messaging, and variable APIs.
		 */
		/**
		 * @brief Returns installed plugin list.
		 * @return Immutable plugin list.
		 */
		[[nodiscard]] const QList<Plugin>        &plugins() const;
		/**
		 * @brief Moves an installed non-global plugin one position among world plugins in dispatch order.
		 * @param pluginId Plugin identifier to move.
		 * @param delta Direction, exactly `-1` or `1`.
		 * @return `true` when the plugin order changed.
		 */
		bool                                      reorderPlugin(const QString &pluginId, int delta);
		/**
		 * @brief Loads plugin file and installs plugin.
		 * @param fileName Plugin XML file path.
		 * @param error Optional output error message.
		 * @param markGlobal Mark loaded plugin as global when `true`.
		 * @return `true` on successful load/install.
		 */
		bool loadPluginFile(const QString &fileName, QString *error = nullptr, bool markGlobal = false);
		/**
		 * @brief Resolves the stable identity of a plugin owned by a specific Lua engine instance.
		 * @param pluginId Plugin identifier.
		 * @param engineInstanceId Lua engine instance identity.
		 * @return Stable plugin identity, or no value when the engine is no longer current.
		 */
		[[nodiscard]] std::optional<LuaCallbackPluginsSnapshotState::RuntimeIdentity>
		pluginRuntimeIdentity(const QString &pluginId, quint64 engineInstanceId) const;
		/**
		 * @brief Imports XML rules and variables into one stable plugin runtime instance.
		 * @param xml XML payload text.
		 * @param pluginId Destination plugin identifier.
		 * @param expectedIdentity Stable destination identity captured by the caller.
		 * @param mask Import mask.
		 * @return Import result payload.
		 */
		XmlImportResult
		     importPluginXml(const QString &xml, const QString &pluginId,
			                 const LuaCallbackPluginsSnapshotState::RuntimeIdentity &expectedIdentity,
			                 unsigned long                                           mask);
		/**
		 * @brief Unloads installed plugin.
		 * @param pluginId Plugin id to unload.
		 * @param error Optional output error message.
		 * @return `true` on successful unload.
		 */
		bool unloadPlugin(const QString &pluginId, QString *error = nullptr);
		/**
		 * @brief Enables/disables plugin.
		 * @param pluginId Plugin id to update.
		 * @param enable Enable plugin when `true`, disable otherwise.
		 * @return `true` when state change succeeds.
		 */
		bool enablePlugin(const QString &pluginId, bool enable);
		/**
		 * @brief Returns whether a plugin id is currently installed.
		 * @param pluginId Plugin id to check.
		 * @return `true` when the plugin is installed.
		 */
		[[nodiscard]] bool    isPluginInstalled(const QString &pluginId) const;
		/**
		 * @brief Resolves a plugin identifier by ID, or by plugin name for lifecycle APIs.
		 * @param pluginIdOrName Plugin ID or plugin name.
		 * @return Canonical plugin ID, or empty when no plugin matches.
		 */
		[[nodiscard]] QString resolvePluginIdOrName(const QString &pluginIdOrName) const;
		/**
		 * @brief Checks plugin support level for a named callback routine.
		 * @param pluginId Plugin id to query.
		 * @param routine Callback routine name.
		 * @return Support code for the requested callback.
		 */
		[[nodiscard]] int     pluginSupports(const QString &pluginId, const QString &routine) const;
		/**
		 * @brief Calls plugin callback routine with string argument.
		 * @param pluginId Target plugin id.
		 * @param routine Callback routine name.
		 * @param argument String argument forwarded to callback.
		 * @param callingPluginId Optional originating plugin id.
		 * @return Plugin callback result code.
		 */
		int callPlugin(const QString &pluginId, const QString &routine, const QString &argument,
		               const QString &callingPluginId = QString());
#ifdef QMUD_ENABLE_LUA_SCRIPTING
		/**
		 * @brief Calls plugin callback routine with forwarded Lua arguments.
		 * @param pluginId Target plugin id.
		 * @param routine Callback routine name.
		 * @param callerState Lua state containing arguments.
		 * @param firstArg First Lua argument index to forward.
		 * @param callingPluginId Optional originating plugin id.
		 * @return Plugin callback result code.
		 */
		int callPluginLua(const QString &pluginId, const QString &routine, lua_State *callerState,
		                  int firstArg, const QString &callingPluginId = QString());
#endif
		/**
		 * @brief Broadcasts plugin message packet to installed plugins.
		 * @param message Numeric message id.
		 * @param text Message payload text.
		 * @param callingPluginId Originating plugin id.
		 * @param callingPluginName Originating plugin display name.
		 * @return Broadcast result code.
		 */
		int broadcastPlugin(long message, const QString &text, const QString &callingPluginId,
		                    const QString &callingPluginName);
		/**
		 * @brief Broadcasts plugin message packet to an explicit recipient snapshot.
		 * @param message Numeric message id.
		 * @param text Message payload text.
		 * @param callingPluginId Originating plugin id.
		 * @param callingPluginName Originating plugin display name.
		 * @param recipients Explicit Lua recipient engines.
		 * @param callbackSnapshot Optional unified runtime snapshot propagated to callback scopes.
		 * @return Number of plugins that handled `OnPluginBroadcast`.
		 */
		int
		broadcastPluginToRecipients(long message, const QString &text, const QString &callingPluginId,
		                            const QString                                    &callingPluginName,
		                            const QVector<QSharedPointer<LuaCallbackEngine>> &recipients,
		                            const QSharedPointer<const LuaCallbackSnapshot>  &callbackSnapshot = {});
		/**
		 * @brief Computes the number of plugin recipients for `OnPluginBroadcast`.
		 * @param callingPluginId Originating plugin id excluded from recipients.
		 * @return Number of plugins that would receive a broadcast packet.
		 */
		[[nodiscard]] int broadcastPluginRecipientCount(const QString &callingPluginId) const;
		/**
		 * @brief Returns executable plugin Lua engines excluding the calling plugin id.
		 * @param callingPluginId Originating plugin id excluded from recipients.
		 * @return Executable plugin Lua engine snapshot in plugin-order.
		 */
		[[nodiscard]] QVector<QSharedPointer<LuaCallbackEngine>>
		    broadcastPluginRecipientSnapshot(const QString &callingPluginId) const;
		/**
		 * @brief Sets per-plugin filter for `OnPluginAsyncResult` callback delivery.
		 * @param pluginId Target plugin id.
		 * @param apiNames Normalized API-name filter set.
		 * @param allowAll Deliver all API completions when `true`.
		 * @return Script error/status code.
		 */
		int setPluginAsyncResultFilter(const QString &pluginId, const QSet<QString> &apiNames, bool allowAll);
		/**
		 * @brief Queues `OnPluginAsyncResult` callback to one plugin.
		 * @param asyncRequest Originating plugin-engine identity and completion request id.
		 * @param apiName API function name.
		 * @param ok Completion success flag.
		 * @param errorCode Error code when `ok` is false.
		 * @param payload Optional completion payload.
		 */
		void                      dispatchPluginAsyncResult(const LuaPluginAsyncResultRequest &asyncRequest,
		                                                    const QString &apiName, bool ok, int errorCode,
		                                                    const QString &payload = QString());
		/**
		 * @brief In-client chat network APIs.
		 */
		/**
		 * @brief Starts listening for incoming chat calls.
		 * @param port Local port to listen on.
		 * @return Chat API status code.
		 */
		int                       chatAcceptCalls(short port);
		/**
		 * @brief Connects to remote chat server.
		 * @param server Remote host or IP.
		 * @param port Remote chat port.
		 * @param zChat Enable ZChat protocol mode when `true`.
		 * @return Chat API status code.
		 */
		int                       chatCall(const QString &server, long port, bool zChat);
		/**
		 * @brief Disconnects one chat connection by id.
		 * @param id Chat connection id.
		 * @return Chat API status code.
		 */
		int                       chatDisconnect(long id);
		/**
		 * @brief Disconnects all chat connections.
		 * @return Chat API status code.
		 */
		int                       chatDisconnectAll();
		/**
		 * @brief Sends chat message to all peers.
		 * @param message Message text.
		 * @param emote Send as emote when `true`.
		 * @return Chat API status code.
		 */
		int                       chatEverybody(const QString &message, bool emote);
		/**
		 * @brief Resolves chat connection id by peer name.
		 * @param who Peer display name.
		 * @return Connection id, or 0 when not found.
		 */
		[[nodiscard]] long        chatGetId(const QString &who) const;
		/**
		 * @brief Sends message to named chat group.
		 * @param group Group name.
		 * @param message Message text.
		 * @param emote Send as emote when `true`.
		 * @return Chat API status code.
		 */
		int                       chatGroup(const QString &group, const QString &message, bool emote);
		/**
		 * @brief Sends message to specific chat id.
		 * @param id Chat connection id.
		 * @param message Message text.
		 * @param emote Send as emote when `true`.
		 * @return Chat API status code.
		 */
		int                       chatId(long id, const QString &message, bool emote);
		/**
		 * @brief Sends low-level chat protocol message code.
		 * @param id Chat connection id.
		 * @param message Protocol message code.
		 * @param text Message payload text.
		 * @return Chat API status code.
		 */
		[[nodiscard]] int         chatMessage(long id, short message, const QString &text) const;
		/**
		 * @brief Changes local chat display name.
		 * @param newName New local chat display name.
		 * @return Chat API status code.
		 */
		int                       chatNameChange(const QString &newName);
		/**
		 * @brief Emits chat note/notification locally.
		 * @param noteType Note type code.
		 * @param message Note message text.
		 */
		void                      chatNote(short noteType, const QString &message);
		/**
		 * @brief Pastes clipboard text to all chat peers.
		 * @return Chat API status code.
		 */
		int                       chatPasteEverybody();
		/**
		 * @brief Pastes clipboard text to one chat peer.
		 * @param id Chat connection id.
		 * @return Chat API status code.
		 */
		int                       chatPasteText(long id);
		/**
		 * @brief Requests peer connection-list preview.
		 * @param id Chat connection id.
		 * @return Chat API status code.
		 */
		[[nodiscard]] int         chatPeekConnections(long id) const;
		/**
		 * @brief Sends private chat message to named peer.
		 * @param who Peer display name.
		 * @param message Message text.
		 * @param emote Send as emote when `true`.
		 * @return Chat API status code.
		 */
		int                       chatPersonal(const QString &who, const QString &message, bool emote);
		/**
		 * @brief Sends ping to chat peer.
		 * @param id Chat connection id.
		 * @return Chat API status code.
		 */
		[[nodiscard]] int         chatPing(long id) const;
		/**
		 * @brief Requests full connection list from peer.
		 * @param id Chat connection id.
		 * @return Chat API status code.
		 */
		[[nodiscard]] int         chatRequestConnections(long id) const;
		/**
		 * @brief Initiates file transfer to chat peer.
		 * @param id Chat connection id.
		 * @param path Local file path to send.
		 * @return Chat API status code.
		 */
		int                       chatSendFile(long id, const QString &path);
		/**
		 * @brief Stops listening for incoming chat calls.
		 * @return Chat API status code.
		 */
		int                       chatStopAcceptingCalls();
		/**
		 * @brief Cancels active file transfer for connection.
		 * @param id Chat connection id.
		 * @return Chat API status code.
		 */
		int                       chatStopFileTransfer(long id);
		/**
		 * @brief Returns chat connection info by info selector code.
		 * @param id Chat connection id.
		 * @param infoType Info selector code.
		 * @return Requested info value.
		 */
		[[nodiscard]] QVariant    chatInfo(long id, int infoType) const;
		/**
		 * @brief Returns list of active chat connection ids.
		 * @return Active chat connection ids.
		 */
		[[nodiscard]] QList<long> chatList() const;
		/**
		 * @brief Returns chat option value for a specific connection.
		 * @param id Chat connection id.
		 * @param optionName Option name.
		 * @return Option value.
		 */
		[[nodiscard]] QVariant    chatOption(long id, const QString &optionName) const;
		/**
		 * @brief Sets chat connection option.
		 * @param id Chat connection id.
		 * @param optionName Option name.
		 * @param value Option value text.
		 * @return Chat API status code.
		 */
		int                       chatSetOption(long id, const QString &optionName, const QString &value);
		/**
		 * @brief Queues complete plugin state for throttled background persistence.
		 * @param pluginId Plugin id to save.
		 * @param scripted Mark save as scripted when `true`.
		 * @param error Optional output error message.
		 * @return Save request acceptance status code.
		 */
		int  savePluginState(const QString &pluginId, bool scripted = false, QString *error = nullptr);
		/**
		 * @brief Queues plugin state after any nested save callback completes.
		 * @param pluginId Plugin id to save.
		 * @param scripted Mark save as scripted when `true`.
		 */
		void savePluginStateAsync(const QString &pluginId, bool scripted);
		/**
		 * @brief Runs final plugin close/save callbacks once and seals further state publication.
		 */
		void finalizePluginStateForClose();
		/**
		 * @brief Returns plugin metadata value by info selector code.
		 * @param pluginId Plugin id to query.
		 * @param infoType Info selector code.
		 * @return Requested metadata value.
		 */
		[[nodiscard]] QVariant pluginInfo(const QString &pluginId, int infoType) const;
		/**
		 * @brief Returns current native shim CallPlugin routing state.
		 * @param pluginId Native shim id or name.
		 * @return Native CallPlugin context resolved on the runtime thread.
		 */
		[[nodiscard]] QMudNativePluginRegistry::NativeCallContext
		                          nativePluginCallContext(const QString &pluginId) const;
		/**
		 * @brief Invalidates plugin metadata caches after native shim runtime state changes.
		 */
		void                      notifyNativePluginStateChanged();
		/**
		 * @brief Returns whether MushReader owns live speech for this runtime.
		 * @return `true` when the native MushReader shim is enabled for the runtime.
		 */
		[[nodiscard]] bool        hasMushReaderLiveSpeechOwner() const;
		/**
		 * @brief Returns whether the enabled MushReader shim may currently speak.
		 * @return `true` when MushReader owns speech and its speech gate is enabled.
		 */
		[[nodiscard]] bool        isMushReaderSpeechEnabled() const;
		/**
		 * @brief Speaks user-initiated scrollback review text through MushReader when it owns speech.
		 * @param text Review or search-result text to speak.
		 * @return `true` when MushReader consumed the review speech request.
		 */
		[[nodiscard]] bool        speakMushReaderReviewText(const QString &text) const;
		/**
		 * @brief Returns whether Qt accessibility speech is enabled when MushReader does not own speech.
		 * @return `true` when Qt accessibility speech announcements are enabled.
		 */
		[[nodiscard]] bool        isQtAccessibilitySpeechEnabled() const;
		/**
		 * @brief Lists installed plugin ids in current order.
		 * @return Plugin id list.
		 */
		[[nodiscard]] QStringList pluginIdList() const;
		/**
		 * @brief Returns plugin variable value or empty string.
		 * @param pluginId Plugin id to query.
		 * @param name Plugin variable name.
		 * @return Variable value, or empty string when missing.
		 */
		[[nodiscard]] QString     pluginVariableValue(const QString &pluginId, const QString &name) const;
		/**
		 * @brief Looks up plugin variable into output parameter.
		 * @param pluginId Plugin id to query.
		 * @param name Boundary-normalized name; raw QString inputs normalize once on conversion.
		 * @param value Output variable value.
		 * @return `true` when the variable exists.
		 */
		bool findPluginVariable(const QString &pluginId, const QMudVariableMapUtils::Name &name,
		                        QString &value) const;
		/**
		 * @brief Sets plugin variable value.
		 * @param pluginId Plugin id to update.
		 * @param name Boundary-normalized name; raw QString inputs normalize once on conversion.
		 * @param value New variable value.
		 */
		void setPluginVariableValue(const QString &pluginId, const QMudVariableMapUtils::Name &name,
		                            const QString &value);
		/**
		 * @brief Deletes a plugin variable using the same case-insensitive scope as GetVariable/SetVariable.
		 * @param pluginId Plugin id to update.
		 * @param name Boundary-normalized name; raw QString inputs normalize once on conversion.
		 * @return API status code.
		 */
		int  deletePluginVariable(const QString &pluginId, const QMudVariableMapUtils::Name &name);
		/**
		 * @brief Lists variable names for plugin.
		 * @param pluginId Plugin id to query.
		 * @return Variable name list.
		 */
		[[nodiscard]] QStringList pluginVariableList(const QString &pluginId) const;
		/**
		 * @brief Builds a name/value snapshot of plugin variables.
		 * @param pluginId Plugin id to query.
		 * @param values Output variable map when plugin exists.
		 * @return `true` when plugin exists and snapshot was written.
		 */
		bool pluginVariableSnapshot(const QString &pluginId, QMudVariableMapUtils::VariableMap &values) const;
		/**
		 * @brief Lists trigger names for plugin.
		 * @param pluginId Plugin id to query.
		 * @return Trigger name list.
		 */
		[[nodiscard]] QStringList   pluginTriggerList(const QString &pluginId) const;
		/**
		 * @brief Lists alias names for plugin.
		 * @param pluginId Plugin id to query.
		 * @return Alias name list.
		 */
		[[nodiscard]] QStringList   pluginAliasList(const QString &pluginId) const;
		/**
		 * @brief Lists timer names for plugin.
		 * @param pluginId Plugin id to query.
		 * @return Timer name list.
		 */
		[[nodiscard]] QStringList   pluginTimerList(const QString &pluginId) const;
		/**
		 * @brief Returns immutable plugin pointer by id.
		 * @param pluginId Plugin id to resolve.
		 * @return Immutable plugin pointer, or `nullptr` when missing.
		 */
		[[nodiscard]] const Plugin *pluginForId(const QString &pluginId) const;
		/**
		 * @brief Stores trigger wildcard captures for world scope.
		 * @param triggerName Trigger name associated with captures.
		 * @param wildcards Positional wildcard captures.
		 * @param namedWildcards Named wildcard captures.
		 */
		void setTriggerWildcards(const QString &triggerName, const QStringList &wildcards,
		                         const QMap<QString, QString> &namedWildcards);
		/**
		 * @brief Stores alias wildcard captures for world scope.
		 * @param aliasName Alias name associated with captures.
		 * @param wildcards Positional wildcard captures.
		 * @param namedWildcards Named wildcard captures.
		 */
		void setAliasWildcards(const QString &aliasName, const QStringList &wildcards,
		                       const QMap<QString, QString> &namedWildcards);
		/**
		 * @brief Reads world trigger wildcard by numeric/name key.
		 * @param triggerName Trigger name for lookup context.
		 * @param wildcardName Wildcard index/name key.
		 * @param value Output wildcard value when found.
		 * @return `true` when lookup succeeds.
		 */
		bool triggerWildcard(const QString &triggerName, const QString &wildcardName, QString &value) const;
		/**
		 * @brief Reads world alias wildcard by numeric/name key.
		 * @param aliasName Alias name for lookup context.
		 * @param wildcardName Wildcard index/name key.
		 * @param value Output wildcard value when found.
		 * @return `true` when lookup succeeds.
		 */
		bool aliasWildcard(const QString &aliasName, const QString &wildcardName, QString &value) const;
		/**
		 * @brief Stores trigger wildcard captures for a plugin trigger.
		 * @param pluginId Plugin id owning the trigger.
		 * @param triggerName Trigger name associated with captures.
		 * @param wildcards Positional wildcard captures.
		 * @param namedWildcards Named wildcard captures.
		 */
		void setPluginTriggerWildcards(const QString &pluginId, const QString &triggerName,
		                               const QStringList            &wildcards,
		                               const QMap<QString, QString> &namedWildcards);
		/**
		 * @brief Stores alias wildcard captures for a plugin alias.
		 * @param pluginId Plugin id owning the alias.
		 * @param aliasName Alias name associated with captures.
		 * @param wildcards Positional wildcard captures.
		 * @param namedWildcards Named wildcard captures.
		 */
		void setPluginAliasWildcards(const QString &pluginId, const QString &aliasName,
		                             const QStringList            &wildcards,
		                             const QMap<QString, QString> &namedWildcards);
		/**
		 * @brief Reads plugin trigger wildcard by numeric/name key.
		 * @param pluginId Plugin id owning the trigger.
		 * @param triggerName Trigger name for lookup context.
		 * @param wildcardName Wildcard index/name key.
		 * @param value Output wildcard value when found.
		 * @return `true` when lookup succeeds.
		 */
		bool pluginTriggerWildcard(const QString &pluginId, const QString &triggerName,
		                           const QString &wildcardName, QString &value) const;
		/**
		 * @brief Reads plugin alias wildcard by numeric/name key.
		 * @param pluginId Plugin id owning the alias.
		 * @param aliasName Alias name for lookup context.
		 * @param wildcardName Wildcard index/name key.
		 * @param value Output wildcard value when found.
		 * @return `true` when lookup succeeds.
		 */
		bool pluginAliasWildcard(const QString &pluginId, const QString &aliasName,
		                         const QString &wildcardName, QString &value) const;
		/**
		 * @brief Include/comment and output line-buffer APIs.
		 */
		/**
		 * @brief Returns include blocks list.
		 * @return Immutable include block list.
		 */
		[[nodiscard]] const QList<Include> &includes() const;
		/**
		 * @brief Returns world comment text.
		 * @return World comment text.
		 */
		[[nodiscard]] QString               comments() const;
		/**
		 * @brief Appends line entry to output buffer.
		 * @param text Line text.
		 * @param flags Line flags bitmask.
		 * @param hardReturn Mark line as hard-return terminated when `true`.
		 * @param time Timestamp associated with the line.
		 */
		void                                addLine(const QString &text, int flags, bool hardReturn = true,
		                                            const QDateTime &time = QDateTime::currentDateTimeUtc());
		/**
		 * @brief Appends styled line entry to output buffer.
		 * @param text Line text.
		 * @param flags Line flags bitmask.
		 * @param spans Style spans applied to `text`.
		 * @param hardReturn Mark line as hard-return terminated when `true`.
		 * @param time Timestamp associated with the line.
		 */
		void addLine(const QString &text, int flags, const QVector<StyleSpan> &spans, bool hardReturn = true,
		             const QDateTime &time = QDateTime::currentDateTimeUtc());
		/**
		 * @brief Returns immutable output line buffer.
		 * @return Immutable buffered line list.
		 */
		[[nodiscard]] const IndexedRingBuffer<LineEntry> &lines() const;
		/**
		 * @brief Returns whether buffered output line numbers form one increasing consecutive sequence.
		 * @return `true` when every adjacent buffered line number differs by exactly one.
		 */
		[[nodiscard]] bool                                outputLineNumbersContiguous() const;
		/**
		 * @brief Returns a shallow output snapshot suitable for session-state persistence.
		 * @return Output buffer and transient hidden line identity to exclude while serializing.
		 */
		[[nodiscard]] SessionStateOutputSnapshot          sessionStateOutputSnapshot() const;
		/**
		 * @brief Enables/disables the session-state output-buffer save seal.
		 * @param sealed Seal state.
		 *
		 * While sealed, runtime line-buffer mutations are ignored so an async session-state
		 * writer can serialize a shallow ring-buffer snapshot without detaching the backing
		 * store.
		 */
		void                                              setSessionStateOutputBufferSealed(bool sealed);
		/**
		 * @brief Returns whether the output buffer is sealed for session-state persistence.
		 * @return `true` when line-buffer mutations are currently ignored.
		 */
		[[nodiscard]] bool                                isSessionStateOutputBufferSealed() const;
		/**
		 * @brief Replaces buffered output lines and rebuilds the attached view.
		 * @param lines Replacement buffered output lines.
		 */
		void replaceOutputLines(const IndexedRingBuffer<LineEntry> &lines);
		/**
		 * @brief Replaces buffered output lines and rebuilds the attached view.
		 * @param lines Replacement buffered output lines.
		 */
		void replaceOutputLines(const QVector<LineEntry> &lines);
		/**
		 * @brief Marks the last buffered input line as hard-return terminated when pending.
		 *
		 * This is used when the view injects a synthetic visual separator (for example, when
		 * keeping echoed commands on the same line) so runtime line state remains consistent
		 * with the rendered document after rebuilds.
		 */
		void finalizePendingInputLineHardReturn();
		/**
		 * @brief Terminates the last non-empty buffered line when it is still open.
		 */
		void finalizeOpenOutputLineHardReturn();
		/**
		 * @brief Clears hard-return termination flag on the last buffered line when set.
		 *
		 * Used by keep-on-same-line echo flow when the view consumes a trailing
		 * line break from the existing rendered output.
		 */
		void clearLastLineHardReturn();
		/**
		 * @brief Begins temporary incoming-line context for Lua callbacks.
		 * @param text Incoming line text.
		 * @param flags Line flags bitmask.
		 * @param spans Style spans applied to `text`.
		 * @param hardReturn Mark line as hard-return terminated when `true`.
		 */
		void beginIncomingLineLuaContext(const QString &text, int flags, const QVector<StyleSpan> &spans,
		                                 bool hardReturn = true);
		/**
		 * @brief Reserves the active incoming Lua-context line in the output buffer.
		 * @param partialLineRevision Presented partial-line identity being reserved, or no value when the
		 * caller is not reserving a partial presentation.
		 * @return `true` when an active incoming line is buffered or already buffered.
		 */
		bool reserveIncomingLineLuaContextInBuffer(std::optional<quint64> partialLineRevision = std::nullopt);
		/**
		 * @brief Updates the buffered active incoming Lua-context line after trigger processing.
		 * @param text Final displayed line text.
		 * @param flags Line flags bitmask.
		 * @param spans Final displayed style spans.
		 * @param hardReturn Mark line as hard-return terminated when `true`.
		 * @return `true` when the active incoming line was updated in the buffer.
		 */
		bool updateBufferedIncomingLineLuaContext(const QString &text, int flags,
		                                          const QVector<StyleSpan> &spans, bool hardReturn = true);
		/**
		 * @brief Removes the buffered active incoming Lua-context line when output is omitted.
		 * @return `true` when a buffered active incoming line was removed.
		 */
		bool removeBufferedIncomingLineLuaContext();
		/**
		 * @brief Hides the buffered active incoming Lua-context line while replacement output is pending.
		 * @return `true` when a buffered active incoming line was hidden.
		 */
		bool hideBufferedIncomingLineLuaContextForReplacement();
		/**
		 * @brief Returns the absolute line number for the active incoming Lua-context line.
		 * @return Positive absolute line number, or `0` when no active line exists.
		 */
		[[nodiscard]] qint64 incomingLineLuaContextAbsoluteNumber() const;
		/**
		 * @brief Removes a still-hidden omitted-line replacement anchor by absolute line number.
		 * @param absoluteLineNumber Absolute line number from `LineEntry::lineNumber`.
		 * @return `true` when a hidden anchor was removed.
		 */
		bool                 removeHiddenLuaContextLineByAbsoluteNumber(qint64 absoluteLineNumber);
		/**
		 * @brief Inserts or replaces callback output relative to a stable trigger output anchor.
		 * @param anchorLineNumber Absolute line number of the trigger line captured at dispatch.
		 * @param anchorBufferIndex One-based Lua buffer position captured with the anchor identity.
		 * @param anchorRelativeOffset Zero-based output offset from the anchor line.
		 * @param replaceAnchor Replace the hidden anchor entry instead of inserting after it.
		 * @param text Output text.
		 * @param flags Line flags.
		 * @param spans Style spans.
		 * @param hardReturn Hard-return state.
		 * @param outputStreamId Callback output stream that owns the anchored insertion cursor.
		 * @param anchorState Shared presentation state maintained with the insertion cursor.
		 * @param resolvedAnchorBufferIndex Receives the anchor's current one-based position after write.
		 * @param outputIdentity Stable source and result identities for deferred callback output.
		 * @return `true` when runtime line state changed.
		 */
		bool                 writeLuaCallbackOutputAtLineAnchor(
		    qint64 anchorLineNumber, int anchorBufferIndex, int anchorRelativeOffset, bool replaceAnchor,
		    const QString &text, int flags, const QVector<StyleSpan> &spans, bool hardReturn,
		    quint64 outputStreamId = 0, const std::shared_ptr<LuaCallbackOutputAnchorState> &anchorState = {},
		    int *resolvedAnchorBufferIndex = nullptr, const LuaCallbackOutputIdentity &outputIdentity = {});
		/**
		 * @brief Parses ANSI callback output and writes it relative to a stable output anchor.
		 * @param anchorLineNumber Absolute line number of the callback output anchor.
		 * @param anchorBufferIndex One-based buffer position captured for the anchor.
		 * @param anchorRelativeOffset Zero-based output offset from the anchor.
		 * @param replaceAnchor Replace the hidden anchor entry when `true`.
		 * @param text ANSI output text.
		 * @param flags Line flags captured for the callback output.
		 * @param outputStreamId Callback output stream that owns the anchored insertion cursor.
		 * @param anchorState Shared presentation state maintained with the insertion cursor.
		 * @param resolvedAnchorBufferIndex Receives the anchor's current one-based position after write.
		 * @param outputIdentity Stable source and result identities for deferred callback output.
		 * @return `true` when the anchored output was written.
		 */
		bool writeLuaCallbackAnsiOutputAtLineAnchor(
		    qint64 anchorLineNumber, int anchorBufferIndex, int anchorRelativeOffset, bool replaceAnchor,
		    const QString &text, int flags, quint64 outputStreamId = 0,
		    const std::shared_ptr<LuaCallbackOutputAnchorState> &anchorState = {},
		    int *resolvedAnchorBufferIndex = nullptr, const LuaCallbackOutputIdentity &outputIdentity = {});
		/**
		 * @brief Writes unanchored callback output with its captured flags and bookmark transfer identity.
		 * @param text Output text.
		 * @param flags Line flags captured by the callback.
		 * @param spans Style spans for @p text.
		 * @param hardReturn Complete the final logical line when `true`.
		 * @param outputIdentity Stable source and result identities for deferred callback output.
		 * @return `true` when the complete output mutation was committed.
		 */
		bool writeLuaCallbackOutput(const QString &text, int flags, const QVector<StyleSpan> &spans,
		                            bool hardReturn, const LuaCallbackOutputIdentity &outputIdentity = {});
		/**
		 * @brief Writes unanchored ANSI callback output with its captured bookmark transfer identity.
		 * @param text ANSI output text.
		 * @param flags Line flags captured by the callback.
		 * @param outputIdentity Stable source and result identities for deferred callback output.
		 * @return `true` when the complete output mutation was committed.
		 */
		bool writeLuaCallbackAnsiOutput(const QString &text, int flags,
		                                const LuaCallbackOutputIdentity &outputIdentity = {});
		/**
		 * @brief Allocates a process-unique anchored-output insertion stream identifier.
		 * @return Nonzero insertion stream identifier.
		 */
		[[nodiscard]] static quint64 allocateOutputInsertionStreamId();
		/**
		 * @brief Releases all anchored insertion cursors owned by a completed callback output stream.
		 */
		void                         releaseLuaCallbackOutputStream(quint64 outputStreamId);
		/**
		 * @brief Returns currently retained callback output cursors for regression diagnostics.
		 */
		[[nodiscard]] qsizetype      luaCallbackOutputCursorCount() const;
		/**
		 * @brief Begins a runtime-output view notification batch.
		 */
		void                         beginOutputViewMutationBatch();
		/**
		 * @brief Ends a runtime-output view notification batch and flushes pending view refresh.
		 */
		void                         endOutputViewMutationBatch();
		/**
		 * @brief Ends current incoming-line Lua context.
		 */
		void                         endIncomingLineLuaContext();
		/**
		 * @brief Marks current Lua-context line as buffered.
		 */
		void                         markIncomingLineLuaContextBuffered();
		/**
		 * @brief Marks current Lua-context line as committed.
		 */
		void                         markIncomingLineLuaContextCommitted();
		/**
		 * @brief Returns the current incoming line's one-based presentation index.
		 * @return Incoming line index, or zero when no incoming line is active.
		 */
		[[nodiscard]] int            incomingLineLuaContextBufferIndex() const;
		/**
		 * @brief Returns buffered Lua-context line entry by index.
		 * @param lineNumber One-based buffer-presentation index.
		 * @param entry Output line entry.
		 * @return `true` when the line exists.
		 */
		bool                         luaContextLineEntry(int lineNumber, LineEntry &entry) const;
		/**
		 * @brief Returns Lua-context/buffer line entry by absolute line number.
		 * @param absoluteLineNumber Absolute line number from `LineEntry::lineNumber`.
		 * @param entry Output line entry.
		 * @return `true` when the absolute line exists.
		 */
		bool luaContextLineEntryByAbsoluteNumber(qint64 absoluteLineNumber, LineEntry &entry) const;
		/**
		 * @brief Returns a bounded callback page using current one-based buffer indexes.
		 * @param firstBufferIndex First one-based buffer index in the requested page.
		 * @param lastBufferIndex Last one-based buffer index in the requested page.
		 * @param lineBufferGeneration Materialized output presentation generation captured with the page.
		 * @param entries Output entries keyed by their current presentation index.
		 * @param recentLinesSnapshot Output current recent lines when @p includeRecentLines is `true`.
		 * @param includeRecentLines Whether to include the recent-text snapshot with the page.
		 * @param materializedLineBufferCount Output count backed by storage or a pending callback line.
		 * @param currentLine Output non-stored current line, when present.
		 * @param currentLineTemplate Output runtime metadata and active style used for a new current line.
		 * @return Current number of lines in the buffer presentation.
		 */
		int luaContextLinePageByBufferIndex(int firstBufferIndex, int lastBufferIndex,
		                                    quint64 &lineBufferGeneration, QHash<int, LineEntry> &entries,
		                                    QStringList &recentLinesSnapshot, bool includeRecentLines = false,
		                                    int                      *materializedLineBufferCount = nullptr,
		                                    std::optional<LineEntry> *currentLine                 = nullptr,
		                                    LineEntry                *currentLineTemplate = nullptr) const;
		/**
		 * @brief Returns buffered Lua-context line count.
		 * @return Buffered Lua-context line count.
		 */
		[[nodiscard]] int luaContextLinesInBufferCount() const;
		/**
		 * @brief Captures a coherent target-world snapshot for a yielded cross-world Lua proxy call.
		 * @param geometryConstrainedMiniWindowName Optional captured miniwindow whose absolute geometry
		 *        must use a coherent current client-size and scale tuple.
		 * @return Target callback snapshot with a count-and-last-line presentation baseline.
		 */
		[[nodiscard]] QSharedPointer<const LuaCallbackSnapshot>
		     luaCallbackSnapshotForBridgedCall(const QString &geometryConstrainedMiniWindowName = {}) const;
		/**
		 * @brief Miniwindow graphics, text, image, and hotspot APIs.
		 */
		/**
		 * @brief Creates or reconfigures a miniwindow.
		 * @param name Miniwindow name.
		 * @param left Left position.
		 * @param top Top position.
		 * @param width Window width.
		 * @param height Window height.
		 * @param position Anchor/position code.
		 * @param flags Miniwindow flags bitmask.
		 * @param background Background colour.
		 * @param pluginId Owning plugin id.
		 * @return API status code.
		 */
		int  windowCreate(const QString &name, int left, int top, int width, int height, int position,
		                  int flags, const QColor &background, const QString &pluginId);
		/**
		 * @brief Shows or hides miniwindow.
		 * @param name Miniwindow name.
		 * @param show Show window when `true`, hide otherwise.
		 * @return API status code.
		 */
		int  windowShow(const QString &name, bool show);
		/**
		 * @brief Deletes miniwindow.
		 * @param name Miniwindow name.
		 * @return API status code.
		 */
		int  windowDelete(const QString &name);
		/**
		 * @brief Begins a miniwindow mutation batch that coalesces `miniWindowsChanged` notifications.
		 * @details Nested batches are supported and only the outermost `endMiniWindowMutationBatch()`
		 * flushes one pending notification.
		 */
		void beginMiniWindowMutationBatch();
		/**
		 * @brief Ends a miniwindow mutation batch and flushes one pending change notification.
		 */
		void endMiniWindowMutationBatch();
		/**
		 * @brief Lists all miniwindow names.
		 * @return Miniwindow name list.
		 */
		[[nodiscard]] QStringList       windowList() const;
		/**
		 * @brief Returns miniwindow metadata by info selector code.
		 * @param name Miniwindow name.
		 * @param infoType Info selector code.
		 * @return Requested metadata value.
		 */
		[[nodiscard]] QVariant          windowInfo(const QString &name, int infoType) const;
		/**
		 * @brief Returns immutable miniwindow by name.
		 * @param name Miniwindow name.
		 * @return Immutable miniwindow pointer, or `nullptr` when missing.
		 */
		[[nodiscard]] const MiniWindow *miniWindow(const QString &name) const;
		/**
		 * @brief Publishes current layout and mouse state for one miniwindow callback snapshot row.
		 */
		void                            publishMiniWindowPresentation(const QString &windowName);
		/**
		 * @brief Converts an output display coordinate to canonical coordinates for an absolute miniwindow.
		 * @param displayPosition Display-space output-client coordinate.
		 * @param windowFlags Miniwindow flags selecting absolute positioning and the active paint layer.
		 * @return Canonical client coordinate, or the input coordinate for a non-absolute miniwindow.
		 */
		[[nodiscard]] QPoint            canonicalMiniWindowClientPosition(const QPoint &displayPosition,
		                                                                  int           windowFlags) const;
		/**
		 * @brief Draws rectangle/frame/fill operation on miniwindow.
		 * @param name Miniwindow name.
		 * @param action Drawing action code.
		 * @param left Left coordinate.
		 * @param top Top coordinate.
		 * @param right Right coordinate.
		 * @param bottom Bottom coordinate.
		 * @param colour1 Primary colour.
		 * @param colour2 Secondary colour.
		 * @return API status code.
		 */
		int windowRectOp(const QString &name, int action, int left, int top, int right, int bottom,
		                 long colour1, long colour2);
		/**
		 * @brief Draws circle/ellipse operation on miniwindow.
		 * @param name Miniwindow name.
		 * @param action Drawing action code.
		 * @param left Left coordinate.
		 * @param top Top coordinate.
		 * @param right Right coordinate.
		 * @param bottom Bottom coordinate.
		 * @param penColour Pen colour.
		 * @param penStyle Pen style code.
		 * @param penWidth Pen width.
		 * @param brushColour Brush colour.
		 * @param brushStyle Brush style code.
		 * @param extra1 Extra mode parameter 1.
		 * @param extra2 Extra mode parameter 2.
		 * @param extra3 Extra mode parameter 3.
		 * @param extra4 Extra mode parameter 4.
		 * @return API status code.
		 */
		int windowCircleOp(const QString &name, int action, int left, int top, int right, int bottom,
		                   long penColour, long penStyle, int penWidth, long brushColour, long brushStyle,
		                   int extra1, int extra2, int extra3, int extra4);
		/**
		 * @brief Draws line segment on miniwindow.
		 * @param name Miniwindow name.
		 * @param x1 Start x coordinate.
		 * @param y1 Start y coordinate.
		 * @param x2 End x coordinate.
		 * @param y2 End y coordinate.
		 * @param penColour Pen colour.
		 * @param penStyle Pen style code.
		 * @param penWidth Pen width.
		 * @return API status code.
		 */
		int windowLine(const QString &name, int x1, int y1, int x2, int y2, long penColour, long penStyle,
		               int penWidth);
		/**
		 * @brief Draws arc segment on miniwindow.
		 * @param name Miniwindow name.
		 * @param left Left bound.
		 * @param top Top bound.
		 * @param right Right bound.
		 * @param bottom Bottom bound.
		 * @param x1 Arc start x.
		 * @param y1 Arc start y.
		 * @param x2 Arc end x.
		 * @param y2 Arc end y.
		 * @param penColour Pen colour.
		 * @param penStyle Pen style code.
		 * @param penWidth Pen width.
		 * @return API status code.
		 */
		int windowArc(const QString &name, int left, int top, int right, int bottom, int x1, int y1, int x2,
		              int y2, long penColour, long penStyle, int penWidth);
		/**
		 * @brief Draws bezier polyline from point list.
		 * @param name Miniwindow name.
		 * @param points Point-list string.
		 * @param penColour Pen colour.
		 * @param penStyle Pen style code.
		 * @param penWidth Pen width.
		 * @return API status code.
		 */
		int windowBezier(const QString &name, const QString &points, long penColour, long penStyle,
		                 int penWidth);
		/**
		 * @brief Draws polygon/polyline from point list.
		 * @param name Miniwindow name.
		 * @param points Point-list string.
		 * @param penColour Pen colour.
		 * @param penStyle Pen style code.
		 * @param penWidth Pen width.
		 * @param brushColour Brush colour.
		 * @param brushStyle Brush style code.
		 * @param closePolygon Close shape when `true`.
		 * @param winding Use winding fill rule when `true`.
		 * @return API status code.
		 */
		int windowPolygon(const QString &name, const QString &points, long penColour, long penStyle,
		                  int penWidth, long brushColour, long brushStyle, bool closePolygon, bool winding);
		/**
		 * @brief Paints gradient-filled rectangle.
		 * @param name Miniwindow name.
		 * @param left Left coordinate.
		 * @param top Top coordinate.
		 * @param right Right coordinate.
		 * @param bottom Bottom coordinate.
		 * @param startColour Gradient start color.
		 * @param endColour Gradient end color.
		 * @param mode Gradient mode code.
		 * @return API status code.
		 */
		int windowGradient(const QString &name, int left, int top, int right, int bottom, long startColour,
		                   long endColour, int mode);
		/**
		 * @brief Creates or updates named miniwindow font resource.
		 * @param name Miniwindow name.
		 * @param fontId Font resource id.
		 * @param fontName Font family name.
		 * @param size Font size.
		 * @param bold Enable bold when `true`.
		 * @param italic Enable italic when `true`.
		 * @param underline Enable underline when `true`.
		 * @param strikeout Enable strikeout when `true`.
		 * @param charset Charset code.
		 * @param pitchAndFamily Pitch/family code.
		 * @return API status code.
		 */
		int windowFont(const QString &name, const QString &fontId, const QString &fontName, double size,
		               bool bold, bool italic, bool underline, bool strikeout, int charset,
		               int pitchAndFamily);
		/**
		 * @brief Returns miniwindow font metadata.
		 * @param name Miniwindow name.
		 * @param fontId Font resource id.
		 * @param infoType Info selector code.
		 * @return Requested font metadata value.
		 */
		[[nodiscard]] QVariant windowFontInfo(const QString &name, const QString &fontId, int infoType) const;
		/**
		 * @brief Lists font ids registered in miniwindow.
		 * @param name Miniwindow name.
		 * @return Font id list.
		 */
		[[nodiscard]] QStringList windowFontList(const QString &name) const;
		/**
		 * @brief Draws text using miniwindow font resource.
		 * @param name Miniwindow name.
		 * @param fontId Font resource id.
		 * @param text Text to draw.
		 * @param left Left bound.
		 * @param top Top bound.
		 * @param right Right bound.
		 * @param bottom Bottom bound.
		 * @param colour Text colour.
		 * @return API status code.
		 */
		int windowText(const QString &name, const QString &fontId, const QString &text, int left, int top,
		               int right, int bottom, long colour);
		/**
		 * @brief Measures clipped text width using the same rectangle semantics as `windowText`.
		 * @param name Miniwindow name.
		 * @param fontId Font resource id.
		 * @param text Text to measure.
		 * @param left Left bound.
		 * @param top Top bound.
		 * @param right Right bound.
		 * @param bottom Bottom bound.
		 * @return Clipped text width in pixels, or API error code.
		 */
		[[nodiscard]] int windowTextPreviewWidth(const QString &name, const QString &fontId,
		                                         const QString &text, int left, int top, int right,
		                                         int bottom) const;
		/**
		 * @brief Draws text into a miniwindow using world-output styling/link parsing semantics.
		 * @param name Miniwindow name.
		 * @param fontId Font resource id.
		 * @param text Text to parse and draw.
		 * @param left Left bound.
		 * @param top Top bound.
		 * @param right Right bound.
		 * @param bottom Bottom bound.
		 * @param colour Fallback default text color when parsed output carries no explicit foreground color.
		 * @param mouseUp Mouse-up callback assigned to generated link hotspots.
		 * @param hotspotPrefix Prefix used for generated hotspot ids.
		 * @param pluginId Owning plugin id.
		 * @param metricsOut Optional render metrics output.
		 * @return Rendered width in pixels or API error code.
		 */
		int windowOutputText(const QString &name, const QString &fontId, const QString &text, int left,
		                     int top, int right, int bottom, long colour, const QString &mouseUp,
		                     const QString &hotspotPrefix, const QString &pluginId,
		                     WindowOutputMetrics *metricsOut = nullptr);
		/**
		 * @brief Authoritative tagged WindowOutputText operation used by internal control flow.
		 * @return Tagged success/failure plus the legacy width-or-error value.
		 */
		WindowOutputTextRenderResult windowOutputTextResult(const QString &name, const QString &fontId,
		                                                    const QString &text, int left, int top, int right,
		                                                    int bottom, long colour, const QString &mouseUp,
		                                                    const QString       &hotspotPrefix,
		                                                    const QString       &pluginId,
		                                                    WindowOutputMetrics *metricsOut = nullptr);
		/**
		 * @brief Computes `windowOutputText` result/metrics without committing rendered pixels, hotspots, or render state.
		 * @param name Miniwindow name.
		 * @param fontId Font resource id.
		 * @param text Text to parse and measure.
		 * @param left Left bound.
		 * @param top Top bound.
		 * @param right Right bound.
		 * @param bottom Bottom bound.
		 * @param colour Fallback default text color.
		 * @param mouseUp Mouse-up callback used for generated links.
		 * @param hotspotPrefix Prefix used for generated hotspot ids.
		 * @param pluginId Owning plugin id.
		 * @param metricsOut Optional preview metrics output.
		 * @return Previewed width in pixels or API error code.
		 */
		int windowOutputTextPreview(const QString &name, const QString &fontId, const QString &text, int left,
		                            int top, int right, int bottom, long colour, const QString &mouseUp,
		                            const QString &hotspotPrefix, const QString &pluginId,
		                            WindowOutputMetrics *metricsOut = nullptr);
		/**
		 * @brief Draws parsed `WindowOutputText` content into a supplied miniwindow atomically.
		 *
		 * Any error leaves the supplied window and output metrics unchanged/empty. This is the common mutation
		 * boundary for authoritative windows and callback-local shadows; callers must not add a second rollback
		 * policy that can drift from it.
		 * @param window Target miniwindow.
		 * @param fontId Font resource id.
		 * @param text Text to parse and draw.
		 * @param left Left bound.
		 * @param top Top bound.
		 * @param right Right bound.
		 * @param bottom Bottom bound.
		 * @param colour Fallback default text color.
		 * @param mouseUp Mouse-up callback assigned to generated link hotspots.
		 * @param hotspotPrefix Prefix used for generated hotspot ids.
		 * @param pluginId Owning plugin id.
		 * @param renderContext World colors, options, custom elements, and entities.
		 * @param metricsOut Optional render metrics output.
		 * @param addedHotspotIdsOut Optional ids of link hotspots created by this render.
		 * @param removedHotspotIdsOut Optional ids of generated hotspots removed by this render.
		 * @return Rendered width in pixels or API error code.
		 */
		static WindowOutputTextRenderResult renderWindowOutputText(
		    MiniWindow &window, const QString &fontId, const QString &text, int left, int top, int right,
		    int bottom, long colour, const QString &mouseUp, const QString &hotspotPrefix,
		    const QString &pluginId, WindowOutputTextRenderContext renderContext,
		    WindowOutputMetrics *metricsOut = nullptr, QStringList *addedHotspotIdsOut = nullptr,
		    QStringList *removedHotspotIdsOut = nullptr);
		/**
		 * @brief Measures text width for a miniwindow font.
		 * @param name Miniwindow name.
		 * @param fontId Font resource id.
		 * @param text Text to measure.
		 * @return Text width in pixels.
		 */
		[[nodiscard]] int      windowTextWidth(const QString &name, const QString &fontId,
		                                       const QString &text) const;
		/**
		 * @brief Sets one pixel in miniwindow backing image.
		 * @param name Miniwindow name.
		 * @param x Pixel x coordinate.
		 * @param y Pixel y coordinate.
		 * @param colour Pixel colour.
		 * @return API status code.
		 */
		int                    windowSetPixel(const QString &name, int x, int y, long colour);
		/**
		 * @brief Reads one pixel value from miniwindow backing image.
		 * @param name Miniwindow name.
		 * @param x Pixel x coordinate.
		 * @param y Pixel y coordinate.
		 * @return Pixel color value.
		 */
		[[nodiscard]] QVariant windowGetPixel(const QString &name, int x, int y) const;
		/**
		 * @brief Creates image from 8x8 monochrome bitmap rows.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param row1 Bitmap row 1 bit.
		 * @param row2 Bitmap row 2 bits.
		 * @param row3 Bitmap row 3 bits.
		 * @param row4 Bitmap row 4 bits.
		 * @param row5 Bitmap row 5 bits.
		 * @param row6 Bitmap row 6 bits.
		 * @param row7 Bitmap row 7 bits.
		 * @param row8 Bitmap row 8 bits.
		 * @return API status code.
		 */
		int windowCreateImage(const QString &name, const QString &imageId, long row1, long row2, long row3,
		                      long row4, long row5, long row6, long row7, long row8);
		/**
		 * @brief Loads image resource from disk.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param filename Source image file path.
		 * @return API status code.
		 */
		int windowLoadImage(const QString &name, const QString &imageId, const QString &filename);
		/**
		 * @brief Loads image resource from memory bytes.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param data Encoded image bytes.
		 * @param swapAlpha Whether to apply MUSHclient's PNG alpha-byte swap.
		 * @return API status code.
		 */
		int windowLoadImageMemory(const QString &name, const QString &imageId, const QByteArray &data,
		                          bool swapAlpha);
		/**
		 * @brief Lists image ids available in miniwindow.
		 * @param name Miniwindow name.
		 * @return Image resource id list.
		 */
		[[nodiscard]] QStringList windowImageList(const QString &name) const;
		/**
		 * @brief Returns image metadata by info selector code.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param infoType Info selector code.
		 * @return Requested image metadata value.
		 */
		[[nodiscard]] QVariant    windowImageInfo(const QString &name, const QString &imageId,
		                                          int infoType) const;
		/**
		 * @brief Resolves whether a miniwindow image exists and has alpha data.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param hasAlpha Output flag set to image alpha availability.
		 * @return `true` when image exists; `false` otherwise.
		 */
		[[nodiscard]] bool        windowImageHasAlpha(const QString &name, const QString &imageId,
		                                              bool &hasAlpha) const;
		/**
		 * @brief Captures rendered image from another miniwindow.
		 * @param name Destination miniwindow name.
		 * @param imageId Destination image resource id.
		 * @param sourceWindow Source miniwindow name.
		 * @return API status code.
		 */
		int windowImageFromWindow(const QString &name, const QString &imageId, const QString &sourceWindow);
		/**
		 * @brief Draws image sub-rectangle into destination rectangle.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param left Destination left.
		 * @param top Destination top.
		 * @param right Destination right.
		 * @param bottom Destination bottom.
		 * @param mode Draw mode code.
		 * @param srcLeft Source left.
		 * @param srcTop Source top.
		 * @param srcRight Source right.
		 * @param srcBottom Source bottom.
		 * @return API status code.
		 */
		int windowDrawImage(const QString &name, const QString &imageId, int left, int top, int right,
		                    int bottom, int mode, int srcLeft, int srcTop, int srcRight, int srcBottom);
		/**
		 * @brief Draws image with opacity blend.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param left Destination left.
		 * @param top Destination top.
		 * @param right Destination right.
		 * @param bottom Destination bottom.
		 * @param opacity Opacity from 0.0 to 1.0.
		 * @param srcLeft Source left.
		 * @param srcTop Source top.
		 * @return API status code.
		 */
		int windowDrawImageAlpha(const QString &name, const QString &imageId, int left, int top, int right,
		                         int bottom, double opacity, int srcLeft, int srcTop);
		/**
		 * @brief Performs image brush draw operation (ellipse/round-rect/etc.).
		 * @param name Miniwindow name.
		 * @param action Drawing action code.
		 * @param left Left coordinate.
		 * @param top Top coordinate.
		 * @param right Right coordinate.
		 * @param bottom Bottom coordinate.
		 * @param penColour Pen colour.
		 * @param penStyle Pen style code.
		 * @param penWidth Pen width.
		 * @param brushColour Brush colour.
		 * @param imageId Brush image id.
		 * @param ellipseWidth Ellipse corner width.
		 * @param ellipseHeight Ellipse corner height.
		 * @return API status code.
		 */
		int windowImageOp(const QString &name, int action, int left, int top, int right, int bottom,
		                  long penColour, long penStyle, int penWidth, long brushColour,
		                  const QString &imageId, int ellipseWidth, int ellipseHeight);
		/**
		 * @brief Composites image with mask and opacity.
		 * @param name Miniwindow name.
		 * @param imageId Source image id.
		 * @param maskId Mask image id.
		 * @param left Destination left.
		 * @param top Destination top.
		 * @param right Destination right.
		 * @param bottom Destination bottom.
		 * @param mode Blend mode code.
		 * @param opacity Opacity from 0.0 to 1.0.
		 * @param srcLeft Source left.
		 * @param srcTop Source top.
		 * @param srcRight Source right.
		 * @param srcBottom Source bottom.
		 * @return API status code.
		 */
		int windowMergeImageAlpha(const QString &name, const QString &imageId, const QString &maskId,
		                          int left, int top, int right, int bottom, int mode, double opacity,
		                          int srcLeft, int srcTop, int srcRight, int srcBottom);
		/**
		 * @brief Extracts alpha channel from image region.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param left Destination left.
		 * @param top Destination top.
		 * @param right Destination right.
		 * @param bottom Destination bottom.
		 * @param srcLeft Source left.
		 * @param srcTop Source top.
		 * @return API status code.
		 */
		int windowGetImageAlpha(const QString &name, const QString &imageId, int left, int top, int right,
		                        int bottom, int srcLeft, int srcTop);
		/**
		 * @brief Blends source image into target using blend mode.
		 * @param name Miniwindow name.
		 * @param imageId Source image id.
		 * @param left Destination left.
		 * @param top Destination top.
		 * @param right Destination right.
		 * @param bottom Destination bottom.
		 * @param mode Blend mode code.
		 * @param opacity Opacity from 0.0 to 1.0.
		 * @param srcLeft Source left.
		 * @param srcTop Source top.
		 * @param srcRight Source right.
		 * @param srcBottom Source bottom.
		 * @return API status code.
		 */
		int windowBlendImage(const QString &name, const QString &imageId, int left, int top, int right,
		                     int bottom, int mode, double opacity, int srcLeft, int srcTop, int srcRight,
		                     int srcBottom);
		/**
		 * @brief Blends source image using a deterministic random sequence for replayed callback work.
		 * @param name Miniwindow name.
		 * @param imageId Source image id.
		 * @param left Destination left.
		 * @param top Destination top.
		 * @param right Destination right.
		 * @param bottom Destination bottom.
		 * @param mode Blend mode code.
		 * @param opacity Opacity from 0.0 to 1.0.
		 * @param srcLeft Source left.
		 * @param srcTop Source top.
		 * @param srcRight Source right.
		 * @param srcBottom Source bottom.
		 * @param randomSeed Seed used for random blend modes.
		 * @return API status code.
		 */
		int windowBlendImageWithRandomSeed(const QString &name, const QString &imageId, int left, int top,
		                                   int right, int bottom, int mode, double opacity, int srcLeft,
		                                   int srcTop, int srcRight, int srcBottom, quint32 randomSeed);
		/**
		 * @brief Applies image filter operation to region.
		 * @param name Miniwindow name.
		 * @param left Left coordinate.
		 * @param top Top coordinate.
		 * @param right Right coordinate.
		 * @param bottom Bottom coordinate.
		 * @param operation Filter operation code.
		 * @param options Filter options value.
		 * @param extra Extra operation parameter.
		 * @return API status code.
		 */
		int windowFilter(const QString &name, int left, int top, int right, int bottom, int operation,
		                 double options, int extra);
		/**
		 * @brief Applies image filter operation using a deterministic random sequence for replayed callback work.
		 * @param name Miniwindow name.
		 * @param left Left coordinate.
		 * @param top Top coordinate.
		 * @param right Right coordinate.
		 * @param bottom Bottom coordinate.
		 * @param operation Filter operation code.
		 * @param options Filter options value.
		 * @param extra Extra operation parameter.
		 * @param randomSeed Seed used for random filter operations.
		 * @return API status code.
		 */
		int windowFilterWithRandomSeed(const QString &name, int left, int top, int right, int bottom,
		                               int operation, double options, int extra, quint32 randomSeed);
		/**
		 * @brief Draws image with affine transform matrix.
		 * @param name Miniwindow name.
		 * @param imageId Image resource id.
		 * @param left Destination left.
		 * @param top Destination top.
		 * @param mode Draw mode code.
		 * @param mxx Matrix xx component.
		 * @param mxy Matrix xy component.
		 * @param myx Matrix yx component.
		 * @param myy Matrix yy component.
		 * @return API status code.
		 */
		int windowTransformImage(const QString &name, const QString &imageId, float left, float top, int mode,
		                         float mxx, float mxy, float myx, float myy);
		/**
		 * @brief Writes miniwindow surface to image file.
		 * @param name Miniwindow name.
		 * @param filename Destination image file path.
		 * @return API status code.
		 */
		int windowWrite(const QString &name, const QString &filename) const;
		/**
		 * @brief Captures a copy of the miniwindow surface image.
		 * @param name Miniwindow name.
		 * @param image Output image copy.
		 * @return API status code.
		 */
		int windowSnapshotImage(const QString &name, QImage &image) const;
		/**
		 * @brief Repositions miniwindow.
		 * @param name Miniwindow name.
		 * @param left Left position.
		 * @param top Top position.
		 * @param position Anchor/position code.
		 * @param flags Positioning flags.
		 * @return API status code.
		 */
		int windowPosition(const QString &name, int left, int top, int position, int flags);
		/**
		 * @brief Resizes miniwindow surface.
		 * @param name Miniwindow name.
		 * @param width New width.
		 * @param height New height.
		 * @param colour Fill color for new area.
		 * @return API status code.
		 */
		int windowResize(const QString &name, int width, int height, long colour);
		/**
		 * @brief Sets miniwindow z-order.
		 * @param name Miniwindow name.
		 * @param zOrder New z-order value.
		 * @return API status code.
		 */
		int windowSetZOrder(const QString &name, int zOrder);
		/**
		 * @brief Adds interactive hotspot rectangle to miniwindow.
		 * @param name Miniwindow name.
		 * @param hotspotId Hotspot id.
		 * @param left Left coordinate.
		 * @param top Top coordinate.
		 * @param right Right coordinate.
		 * @param bottom Bottom coordinate.
		 * @param mouseOver Mouse-over callback.
		 * @param cancelMouseOver Mouse-over cancel callback.
		 * @param mouseDown Mouse-down callback.
		 * @param cancelMouseDown Mouse-down cancel callback.
		 * @param mouseUp Mouse-up callback.
		 * @param tooltip Tooltip text.
		 * @param cursor Cursor code.
		 * @param flags Hotspot flags.
		 * @param pluginId Owning plugin id.
		 * @return API status code.
		 */
		int windowAddHotspot(const QString &name, const QString &hotspotId, int left, int top, int right,
		                     int bottom, const QString &mouseOver, const QString &cancelMouseOver,
		                     const QString &mouseDown, const QString &cancelMouseDown, const QString &mouseUp,
		                     const QString &tooltip, int cursor, int flags, const QString &pluginId);
		/**
		 * @brief Deletes hotspot by id.
		 * @param name Miniwindow name.
		 * @param hotspotId Hotspot id.
		 * @return API status code.
		 */
		int windowDeleteHotspot(const QString &name, const QString &hotspotId);
		/**
		 * @brief Deletes all hotspots from miniwindow.
		 * @param name Miniwindow name.
		 * @return API status code.
		 */
		int windowDeleteAllHotspots(const QString &name);
		/**
		 * @brief Lists hotspot ids for miniwindow.
		 * @param name Miniwindow name.
		 * @return Hotspot id list.
		 */
		[[nodiscard]] QStringList windowHotspotList(const QString &name) const;
		/**
		 * @brief Returns hotspot metadata by info selector code.
		 * @param name Miniwindow name.
		 * @param hotspotId Hotspot id.
		 * @param infoType Info selector code.
		 * @return Requested hotspot metadata.
		 */
		[[nodiscard]] QVariant    windowHotspotInfo(const QString &name, const QString &hotspotId,
		                                            int infoType) const;
		/**
		 * @brief Activates an output-link hotspot generated by @ref windowOutputText.
		 * @param name Miniwindow name.
		 * @param hotspotId Hotspot id.
		 * @param deferDispatch Defer callback dispatch via queued delivery when `true`.
		 * @return API status code.
		 */
		int windowOutputActivate(const QString &name, const QString &hotspotId, bool deferDispatch = false);
		/**
		 * @brief Updates hotspot tooltip text.
		 * @param name Miniwindow name.
		 * @param hotspotId Hotspot id.
		 * @param tooltip New tooltip text.
		 * @return API status code.
		 */
		int windowHotspotTooltip(const QString &name, const QString &hotspotId, const QString &tooltip);
		/**
		 * @brief Moves hotspot rectangle to new coordinates.
		 * @param name Miniwindow name.
		 * @param hotspotId Hotspot id.
		 * @param left Left coordinate.
		 * @param top Top coordinate.
		 * @param right Right coordinate.
		 * @param bottom Bottom coordinate.
		 * @return API status code.
		 */
		int windowMoveHotspot(const QString &name, const QString &hotspotId, int left, int top, int right,
		                      int bottom);
		/**
		 * @brief Assigns drag callbacks to hotspot.
		 * @param name Miniwindow name.
		 * @param hotspotId Hotspot id.
		 * @param moveCallback Drag-move callback name.
		 * @param releaseCallback Drag-release callback name.
		 * @param flags Handler flags.
		 * @param pluginId Owning plugin id.
		 * @return API status code.
		 */
		int windowDragHandler(const QString &name, const QString &hotspotId, const QString &moveCallback,
		                      const QString &releaseCallback, int flags, const QString &pluginId);
		/**
		 * @brief Assigns mouse-wheel callback to hotspot.
		 * @param name Miniwindow name.
		 * @param hotspotId Hotspot id.
		 * @param moveCallback Mouse-wheel callback name.
		 * @param pluginId Owning plugin id.
		 * @return API status code.
		 */
		int windowScrollwheelHandler(const QString &name, const QString &hotspotId,
		                             const QString &moveCallback, const QString &pluginId);
		/**
		 * @brief Shows miniwindow popup menu and returns chosen item id.
		 * @param name Miniwindow name.
		 * @param left Popup x coordinate.
		 * @param top Popup y coordinate.
		 * @param items Menu specification string.
		 * @param pluginId Owning plugin id.
		 * @return Selected menu item id, or empty when canceled.
		 */
		QString windowMenu(const QString &name, int left, int top, const QString &items,
		                   const QString &pluginId) const;

		/**
		 * @brief View binding and runtime-mode/stat counters.
		 */
		/**
		 * @brief Binds runtime to a world view.
		 * @param view World view pointer.
		 */
		void    setView(WorldView *view);
		/**
		 * @brief Applies current runtime settings to every attached presentation view.
		 * @param allowOutputRebuild Whether views may rebuild their output presentation when required.
		 */
		void    applyRuntimeSettingsToPresentationViews(bool allowOutputRebuild = true) const;
		/**
		 * @brief Applies one alpha option and its authoritative presentation effects.
		 * @param key Canonical option key.
		 * @param value Normalized option value.
		 * @param multiline Whether the option is stored in the multiline map.
		 * @param flags Authoritative option metadata flags.
		 */
		void    applyAlphaWorldOption(const QString &key, const QString &value, bool multiline, int flags);
		/**
		 * @brief Rebuilds miniwindow backing stores for the bound view DPR.
		 * @return `true` when at least one miniwindow backing store changed.
		 */
		bool    syncMiniWindowDevicePixelRatioForView();
		/**
		 * @brief Returns bound world view.
		 * @return Bound world view pointer.
		 */
		[[nodiscard]] WorldView *view() const;
		/**
		 * @brief Completion behavior for asynchronous pending-plugin install drains.
		 */
		enum class PluginInstallCompletionMode
		{
			Staged,
			Committed,
		};
		/**
		 * @brief Installs plugins queued for delayed installation.
		 */
		void installPendingPlugins();
		/**
		 * @brief Drains pending plugin installs asynchronously in deterministic order.
		 * @param completion Optional callback invoked after staged/committed completion.
		 * @param mode Completion barrier mode.
		 */
		void
		installPendingPluginsAsync(std::function<void()>       completion = {},
		                           PluginInstallCompletionMode mode = PluginInstallCompletionMode::Committed);
		/**
		 * @brief Enables/disables deferred plugin installation.
		 * @param deferred Defer installs when `true`.
		 */
		void               setPluginInstallDeferred(bool deferred);
		/**
		 * @brief Returns whether plugin installation is currently deferred.
		 * @return `true` when plugin install is deferred.
		 */
		[[nodiscard]] bool pluginInstallDeferred() const;
		/**
		 * @brief Sets default world output background color.
		 * @param colour RGB background color value.
		 */
		void               setBackgroundColour(long colour);
		/**
		 * @brief Returns default world output background color.
		 * @return RGB background color value.
		 */
		[[nodiscard]] long backgroundColour() const;
		/**
		 * @brief Returns whether runtime is in simulate mode.
		 * @return `true` when simulate mode is active.
		 */
		[[nodiscard]] bool doingSimulate() const;
		/**
		 * @brief Returns active world trigger count.
		 * @return Active trigger count.
		 */
		[[nodiscard]] int  triggerCount() const;
		/**
		 * @brief Returns active world alias count.
		 * @return Active alias count.
		 */
		[[nodiscard]] int  aliasCount() const;
		/**
		 * @brief Returns active world timer count.
		 * @return Active timer count.
		 */
		[[nodiscard]] int  timerCount() const;
		/**
		 * @brief Returns macro count.
		 * @return Macro count.
		 */
		[[nodiscard]] int  macroCount() const;
		/**
		 * @brief Returns variable count.
		 * @return Variable count.
		 */
		[[nodiscard]] int  variableCount() const;
		/**
		 * @brief Returns color rule count.
		 * @return Colour-rule count.
		 */
		[[nodiscard]] int  colourCount() const;
		/**
		 * @brief Returns keypad mapping count.
		 * @return Keypad mapping count.
		 */
		[[nodiscard]] int  keypadCount() const;
		/**
		 * @brief Returns printing-style rule count.
		 * @return Printing-style rule count.
		 */
		[[nodiscard]] int  printingStyleCount() const;
		/**
		 * @brief Returns installed plugin count.
		 * @return Installed plugin count.
		 */
		[[nodiscard]] int  pluginCount() const;
		/**
		 * @brief Returns include block count.
		 * @return Include block count.
		 */
		[[nodiscard]] int  includeCount() const;
		/**
		 * @brief Network I/O, command dispatch, and session counters.
		 */
		/**
		 * @brief Accounts for socket reads and queues their remaining text for processing.
		 * @param data Raw socket payload bytes.
		 * @param metadata Read accounting and compression statistics captured with this input batch.
		 */
		void receiveRawData(const QByteArray &data, const WorldSocketInputMetadata &metadata = {});
		/**
		 * @brief Queues input generated by the explicit simulation API.
		 * @param data Simulated incoming bytes.
		 */
		void simulateInput(const QByteArray &data);
		/**
		 * @brief Queues resumption of a Lua callback suspended by a modal string-result API.
		 * @param pluginId Plugin id that owns the suspended callback, or empty for the world script.
		 * @param resumeId Suspended callback id in the owning Lua engine.
		 * @param result Modal result string to return to Lua.
		 */
		void queueLuaModalCallbackResume(const QString &pluginId, quint64 resumeId, const QString &result);
		/**
		 * @brief Opens world socket connection.
		 * @param host Remote host name or IP.
		 * @param port Remote port number.
		 * @return `true` when the connect attempt was started.
		 */
		bool connectToWorld(const QString &host, quint16 port);
		/**
		 * @brief Starts a connection only while the restored asynchronous caller still belongs to the current
		 * connection generation.
		 * @param host Remote host name or IP.
		 * @param port Remote port number.
		 * @return `true` when the guarded connect attempt was started.
		 */
		bool connectToWorldFromCurrentContext(const QString &host, quint16 port);
		/**
		 * @brief Closes active world socket connection.
		 */
		void disconnectFromWorld();
		/**
		 * @brief Disconnects only while the restored asynchronous caller still owns the active connection.
		 * @return `true` when disconnect was accepted for the current connection generation.
		 */
		bool disconnectFromWorldFromCurrentContext();
		/**
		 * @brief Returns native descriptor of current world socket.
		 * @return Native descriptor, or `-1` when unavailable.
		 */
		[[nodiscard]] int  nativeSocketDescriptor() const;
		/**
		 * @brief Adopts an already-connected descriptor into this runtime.
		 * @param descriptor Native descriptor to adopt.
		 * @param nawsNegotiated Whether the preserved connection had active NAWS negotiation.
		 * @param mspNegotiated Whether the preserved connection had active MSP negotiation.
		 * @param mspDefaultSoundUrl MSP default sound URL associated with the preserved connection.
		 * @param mxpDefaultSoundUrl MXP default sound URL associated with the preserved connection.
		 * @param errorMessage Optional output error text.
		 * @param telnetInputState Incomplete worker and runtime Telnet input from the preserved socket.
		 * @return `true` when descriptor adoption succeeds.
		 */
		[[nodiscard]] bool adoptConnectedSocketDescriptor(int descriptor, bool nawsNegotiated,
		                                                  bool              mspNegotiated,
		                                                  const QString    &mspDefaultSoundUrl,
		                                                  const QString    &mxpDefaultSoundUrl,
		                                                  QString          *errorMessage     = nullptr,
		                                                  const QByteArray &telnetInputState = {});
		/**
		 * @brief Closes active/adopted socket immediately for reload reconnect flow.
		 */
		void               closeSocketForReloadReconnect();
		/**
		 * @brief Pauses or resumes processing of incoming socket payload.
		 * @param paused Pause processing when `true`.
		 */
		void               setIncomingSocketDataPaused(bool paused);
		/**
		 * @brief Returns whether incoming socket processing is paused.
		 * @return `true` when incoming processing is paused.
		 */
		[[nodiscard]] bool incomingSocketDataPaused() const;
		/**
		 * @brief Marks next connect callback to skip auto-login/connect-text sends after reload reattach.
		 */
		void               markReloadReattachConnectActionsSuppressed();
		/**
		 * @brief Returns whether reload reattach connect actions are currently suppressed.
		 * @return `true` when next connect callback is marked as reload-reattach suppressed.
		 */
		[[nodiscard]] bool reloadReattachConnectActionsSuppressed() const;
		/**
		 * @brief Consumes one-shot flag that suppresses auto-login/connect-text sends for reload reattach.
		 * @return `true` when auto-login/connect-text should be skipped for current connect callback.
		 */
		[[nodiscard]] bool consumeReloadReattachConnectActionsSuppressed();
		/**
		 * @brief Queues one MCCP v2 enable request for a recovered reattached socket.
		 */
		void               requestMccpResumeAfterReloadReattach();
		/**
		 * @brief Arms first-payload MCCP validation for a reload-reattached descriptor.
		 * @param enabled Enable residual-MCCP probe when `true`.
		 */
		void               configureReloadMccpReattachProbe(bool enabled);
		/**
		 * @brief Sends `look` probe command immediately after reload socket reattach.
		 */
		void               sendReloadReattachLookProbe();
		/**
		 * @brief Arms one-shot timeout that finalizes pending reload MCCP probe decision.
		 */
		void               armReloadMccpProbeTimeout();
		/**
		 * @brief Arms one reload MCCP probe timeout pass.
		 * @param generation Probe generation token.
		 * @param pass Timeout pass index (`0` first 500ms, `1` second 500ms).
		 */
		void               armReloadMccpProbeTimeoutPass(quint64 generation, int pass);
		/**
		 * @brief Cancels pending reload MCCP probe timeout callbacks.
		 */
		void               cancelReloadMccpProbeTimeout();
		/**
		 * @brief Queues telnet negotiation that requests MCCP disable for reload.
		 */
		void               queueMccpDisableForReload();
		/**
		 * @brief Returns whether MCCP is fully disabled after reload negotiation.
		 * @return `true` when no active MCCP stream remains.
		 */
		[[nodiscard]] bool isMccpDisableCompleteForReload() const;
		/**
		 * @brief Returns the current reload MCCP shutdown outcome.
		 * @return Reload MCCP shutdown status.
		 */
		[[nodiscard]] ReloadMccpDisableStatus reloadMccpDisableStatus() const;
		/**
		 * @brief Disarms reload-specific fatal-inflate handling after preparation ends.
		 */
		void                                  clearReloadMccpDisableForReload();
		/**
		 * @brief Requests MCCP shutdown and waits briefly for compression to stop.
		 * @param timeoutMs Maximum wait duration in milliseconds.
		 * @return `true` when MCCP was already inactive or shut down cleanly; `false` on timeout or a
		 * fatal compression failure.
		 */
		[[nodiscard]] bool                    requestMccpDisableForReload(int timeoutMs);
		/**
		 * @brief Sends raw bytes after any Telnet protocol output already pending at the physical write boundary.
		 * @param payload Bytes to send.
		 * @param commandTransaction Optional command transaction resolved by the physical write.
		 * @param gmcpSession Optional native GMCP session identity validated at the physical write.
		 * @return Payload bytes accepted by the socket, excluding protocol output, or a non-positive value on failure.
		 */
		qint64 sendToWorld(const QByteArray                                 &payload,
		                   const QSharedPointer<OutboundCommandTransaction> &commandTransaction = {},
		                   quint64                                           gmcpSession        = 0);
		/**
		 * @brief Sends an exact raw packet through the guarded causal callback transport.
		 * @param payload Raw packet bytes, including any embedded NUL bytes.
		 * @return `true` when the packet was sent immediately or staged for the current connection.
		 */
		bool   sendRawPacketFromCurrentContext(QByteArray payload);
		/**
		 * @brief Increments sent-line counter.
		 */
		void   incrementLinesSent();
		/**
		 * @brief Returns total sent lines for current session.
		 * @return Total sent line count.
		 */
		[[nodiscard]] int            totalLinesSent() const;
		/**
		 * @brief Returns total received lines for current session.
		 * @return Total received line count.
		 */
		[[nodiscard]] int            totalLinesReceived() const;
		/**
		 * @brief Returns unread/new line counter.
		 * @return New line counter.
		 */
		[[nodiscard]] int            newLines() const;
		/**
		 * @brief Sets unread/new line counter.
		 * @param value New unread line counter value.
		 */
		void                         setNewLines(int value);
		/**
		 * @brief Increments unread/new line counter.
		 */
		void                         incrementNewLines();
		/**
		 * @brief Resets unread/new line counter.
		 */
		void                         clearNewLines();
		/**
		 * @brief Requests an ordered script-visible active/inactive transition.
		 * @param active Mark runtime active when `true`.
		 */
		void                         requestActiveState(bool active);
		/**
		 * @brief Queues application-switch focus callbacks without changing the world's active state.
		 * @param focused Whether the application gained focus.
		 */
		void                         notifyApplicationFocusChanged(bool focused);
		/**
		 * @brief Returns active/inactive UI state.
		 * @return `true` when runtime is active.
		 */
		[[nodiscard]] bool           isActive() const;
		/**
		 * @brief Returns whether outstanding-line badges are suppressed.
		 * @return `true` when outstanding-line badges are hidden.
		 */
		[[nodiscard]] bool           doNotShowOutstandingLines() const;
		/**
		 * @brief Sets current action source for command dispatch context.
		 * @param source Action source code.
		 */
		void                         setCurrentActionSource(unsigned short source);
		/**
		 * @brief Returns current action source code.
		 * @return Current action source code.
		 */
		[[nodiscard]] unsigned short currentActionSource() const;
		/**
		 * @brief Increments UTF-8 decode error counter.
		 */
		void                         incrementUtf8ErrorCount();
		/**
		 * @brief Returns UTF-8 decode error counter.
		 * @return UTF-8 error count.
		 */
		[[nodiscard]] int            utf8ErrorCount() const;
		/**
		 * @brief Records last line number that ended with IAC-GA.
		 * @param lineNumber Line number ending with IAC-GA.
		 */
		void                         setLastLineWithIacGa(int lineNumber);
		/**
		 * @brief Returns last line number that ended with IAC-GA.
		 * @return Last IAC-GA line number.
		 */
		[[nodiscard]] int            lastLineWithIacGa() const;
		/**
		 * @brief Increments evaluated-trigger counter.
		 */
		void                         incrementTriggersEvaluated();
		/**
		 * @brief Increments matched-trigger counter.
		 */
		void                         incrementTriggersMatched();
		/**
		 * @brief Increments evaluated-alias counter.
		 */
		void                         incrementAliasesEvaluated();
		/**
		 * @brief Increments matched-alias counter.
		 */
		void                         incrementAliasesMatched();
		/**
		 * @brief Increments fired-timer counter.
		 */
		void                         incrementTimersFired();
		/**
		 * @brief Returns total evaluated triggers this session.
		 * @return Evaluated trigger count.
		 */
		[[nodiscard]] int            triggersEvaluatedCount() const;
		/**
		 * @brief Returns total matched triggers this session.
		 * @return Matched trigger count.
		 */
		[[nodiscard]] int            triggersMatchedThisSession() const;
		/**
		 * @brief Returns total evaluated aliases this session.
		 * @return Evaluated alias count.
		 */
		[[nodiscard]] int            aliasesEvaluatedCount() const;
		/**
		 * @brief Returns total matched aliases this session.
		 * @return Matched alias count.
		 */
		[[nodiscard]] int            aliasesMatchedThisSession() const;
		/**
		 * @brief Returns total fired timers this session.
		 * @return Fired timer count.
		 */
		[[nodiscard]] int            timersFiredThisSession() const;
		/**
		 * @brief Records timestamp of last user-entered command.
		 * @param when Timestamp to store.
		 */
		void                         setLastUserInput(const QDateTime &when);
		/**
		 * @brief Returns timestamp of last user-entered command.
		 * @return Last user input timestamp.
		 */
		[[nodiscard]] QDateTime      lastUserInput() const;
		/**
		 * @brief Loads font file and tracks it for cleanup.
		 * @param path Font file path.
		 * @return API status code.
		 */
		int                          addFontFromFile(const QString &path);
		/**
		 * @brief Validates and optionally loads a world foreground/background image file.
		 * @param fileName Image file path.
		 * @param target Optional image target to receive decoded image or clear state.
		 * @param storedName Optional normalized path storage.
		 * @return API status code.
		 */
		[[nodiscard]] static int     loadWorldImageFile(const QString &fileName, QImage *target = nullptr,
		                                                QString *storedName = nullptr);
		/**
		 * @brief Returns first loaded special-font path.
		 * @return First special-font path.
		 */
		[[nodiscard]] QString        firstSpecialFontPath() const;
		/**
		 * @brief Adds mapper direction pair.
		 * @param direction Forward direction command.
		 * @param reverse Reverse direction command.
		 * @return API status code.
		 */
		int                          addToMapper(const QString &direction, const QString &reverse);
		/**
		 * @brief Adds mapper comment entry.
		 * @param comment Comment text.
		 * @return API status code.
		 */
		int                          addMapperComment(const QString &comment);
		/**
		 * @brief Checks whether mapper text contains characters reserved by MUSHclient map syntax.
		 * @param text Mapper direction, reverse direction, or comment text.
		 * @return True when the text contains a reserved mapper character.
		 */
		[[nodiscard]] static bool    containsReservedMapperCharacter(const QString &text);
		/**
		 * @brief Moves item to front of shift-tab completion list.
		 * @param item Completion item text.
		 * @return API status code.
		 */
		int                          shiftTabCompleteItem(const QString &item);
		/**
		 * @brief Checks whether a shift-tab completion item matches MUSHclient syntax.
		 * @param item Completion item text.
		 * @return True when the item is accepted.
		 */
		[[nodiscard]] static bool    isValidShiftTabCompleteItem(const QString &item);
		/**
		 * @brief Deletes latest mapper entry.
		 * @return API status code.
		 */
		int                          deleteLastMapItem();
		/**
		 * @brief Clears mapper history.
		 * @return API status code.
		 */
		int                          deleteAllMapItems();
		/**
		 * @brief Removes last output lines from buffer.
		 * @param count Number of trailing lines to remove.
		 */
		void                         deleteLines(int count);
		/**
		 * @brief Clears output line buffer.
		 */
		void                         deleteOutput();
		/**
		 * @brief Deletes world variable by name.
		 * @param name Boundary-normalized name; raw QString inputs normalize once on conversion.
		 * @return API status code.
		 */
		int                          deleteVariable(const QMudVariableMapUtils::Name &name);
		/**
		 * @brief Clears queued commands and returns discarded count.
		 * @return Number of discarded commands.
		 */
		[[nodiscard]] int            discardQueuedCommands() const;
		/**
		 * @brief Enables/disables mapper collection.
		 * @param enabled Enable mapping collection when `true`.
		 */
		void                         setMappingEnabled(bool enabled);
		/**
		 * @brief Expands speedwalk notation into commands.
		 * @param speedWalkString Speedwalk text.
		 * @return Expanded command sequence.
		 */
		[[nodiscard]] QString        evaluateSpeedwalk(const QString &speedWalkString) const;
		/**
		 * @brief Executes one command via command processor.
		 * @param text Command text.
		 * @return API status code.
		 */
		[[nodiscard]] int            executeCommand(const QString &text) const;
		/**
		 * @brief Executes one Send Now macro via command processor.
		 *
		 * The caller owns action-source setup; set the runtime source to
		 * `WorldRuntime::eUserMacro` when macro source semantics are required.
		 *
		 * @param text Macro Send Now text.
		 * @param history Add original macro text to history when `true`.
		 * @return API status code.
		 */
		[[nodiscard]] int            executeUserMacroSendNow(const QString &text, bool history) const;
		/**
		 * @brief Executes one direct trigger-script command with priority over queued movement.
		 * @param text Command text.
		 * @return API status code.
		 */
		[[nodiscard]] int            executeCommandWithTriggerPriority(const QString &text) const;
		/**
		 * @brief Gets MXP entity value.
		 * @param name Entity name.
		 * @return Entity value.
		 */
		[[nodiscard]] QString        getEntityValue(const QString &name) const;
		/**
		 * @brief Returns custom MXP entity definitions.
		 * @return Custom entity values keyed by normalized entity name.
		 */
		[[nodiscard]] QMap<QString, QString> customEntitySnapshot() const;
		/**
		 * @brief Sets MXP entity value.
		 * @param name Entity name.
		 * @param value Entity value.
		 */
		void                                 setEntityValue(const QString &name, const QString &value);
		/**
		 * @brief Emits ANSI text through output pipeline.
		 * @param text Text to emit.
		 * @param note Emit as note when `true`.
		 */
		void                                 outputAnsiText(const QString &text, bool note);
		/**
		 * @brief Emits ANSI note text and terminates its final logical line.
		 * @param text Text to emit.
		 */
		void                                 outputAnsiNoteText(const QString &text);
		/**
		 * @brief Returns whether world socket is connected.
		 * @return `true` when connected.
		 */
		[[nodiscard]] bool                   isConnected() const;
		/**
		 * @brief Returns whether NAWS is currently negotiated with the server.
		 * @return `true` when NAWS negotiation is active.
		 */
		[[nodiscard]] bool                   isNawsNegotiated() const;
		/**
		 * @brief Returns whether MSP is currently negotiated with the server.
		 * @return `true` when native MSP command handling is active.
		 */
		[[nodiscard]] bool                   isMspNegotiated() const;
		/**
		 * @brief Returns the connection-scoped MSP default sound URL.
		 * @return Current MSP default URL, or an empty string when unset.
		 */
		[[nodiscard]] const QString         &mspDefaultSoundUrl() const;
		/**
		 * @brief Returns the connection-scoped MXP default sound URL.
		 * @return Current MXP default URL, or an empty string when unset.
		 */
		[[nodiscard]] const QString         &mxpDefaultSoundUrl() const;
		/**
		 * @brief Returns the currently calculated output wrap columns.
		 *
		 * This is the same column value maintained for NAWS window-size updates,
		 * including miniwindow-reserved output space.
		 *
		 * @return Calculated wrap columns, or `0` when not available yet.
		 */
		[[nodiscard]] int                    outputWrapColumns() const;
		/**
		 * @brief Returns current connection phase enum value.
		 * @return Connection phase code.
		 */
		[[nodiscard]] int                    connectPhase() const;
		/**
		 * @brief Returns last-opened preferences page index.
		 * @return Preferences page index.
		 */
		[[nodiscard]] int                    lastPreferencesPage() const;
		/**
		 * @brief Stores last-opened preferences page index.
		 * @param page Preferences page index.
		 */
		void                                 setLastPreferencesPage(int page);
		/**
		 * @brief Returns last expanded trigger-tree group in world preferences.
		 * @return Last expanded trigger group label.
		 */
		[[nodiscard]] QString                lastTriggerTreeExpandedGroup() const;
		/**
		 * @brief Stores last expanded trigger-tree group in world preferences.
		 * @param group Group label to persist.
		 */
		void                                 setLastTriggerTreeExpandedGroup(const QString &group);
		/**
		 * @brief Returns last expanded alias-tree group in world preferences.
		 * @return Last expanded alias group label.
		 */
		[[nodiscard]] QString                lastAliasTreeExpandedGroup() const;
		/**
		 * @brief Stores last expanded alias-tree group in world preferences.
		 * @param group Group label to persist.
		 */
		void                                 setLastAliasTreeExpandedGroup(const QString &group);
		/**
		 * @brief Returns last expanded timer-tree group in world preferences.
		 * @return Last expanded timer group label.
		 */
		[[nodiscard]] QString                lastTimerTreeExpandedGroup() const;
		/**
		 * @brief Stores last expanded timer-tree group in world preferences.
		 * @param group Group label to persist.
		 */
		void                                 setLastTimerTreeExpandedGroup(const QString &group);
		/**
		 * @brief Returns connection start timestamp.
		 * @return Connection start time.
		 */
		[[nodiscard]] QDateTime              connectTime() const;
		/**
		 * @brief Sets disconnect-status flag.
		 * @param ok Disconnect status flag.
		 */
		void                                 setDisconnectOk(bool ok);
		/**
		 * @brief Returns disconnect-status flag.
		 * @return Disconnect status flag.
		 */
		[[nodiscard]] bool                   disconnectOk() const;
		/**
		 * @brief Enables/disables auto-reconnect on link failure.
		 * @param enabled Enable auto-reconnect when `true`.
		 */
		void                                 setReconnectOnLinkFailure(bool enabled);
		/**
		 * @brief Returns auto-reconnect setting.
		 * @return Auto-reconnect flag.
		 */
		[[nodiscard]] bool                   reconnectOnLinkFailure() const;
		/**
		 * @brief Returns timestamp of last status update.
		 * @return Last status timestamp.
		 */
		[[nodiscard]] QDateTime              statusTime() const;
		/**
		 * @brief Resets status timestamp to current time.
		 */
		void                                 resetStatusTime();
		/**
		 * @brief Returns last output/log flush timestamp.
		 * @return Last flush timestamp.
		 */
		[[nodiscard]] QDateTime              lastFlushTime() const;
		/**
		 * @brief Returns watched script file modification timestamp.
		 * @return Script-file modification timestamp.
		 */
		[[nodiscard]] QDateTime              scriptFileModTime() const;
		/**
		 * @brief Returns client startup timestamp.
		 * @return Client startup timestamp.
		 */
		[[nodiscard]] QDateTime              clientStartTime() const;
		/**
		 * @brief Returns world runtime startup timestamp.
		 * @return World startup timestamp.
		 */
		[[nodiscard]] QDateTime              worldStartTime() const;
		/**
		 * @brief Overrides stored client startup timestamp.
		 * @param when Startup timestamp to store.
		 */
		void                                 setClientStartTime(const QDateTime &when);
		/**
		 * @brief Persistence paths, save/load operations, and option mirrors.
		 */
		/**
		 * @brief Sets world file path used by save/load operations.
		 * @param path World file path.
		 */
		void                                 setWorldFilePath(const QString &path);
		/**
		 * @brief Returns world file path used by save/load.
		 * @return World file path.
		 */
		[[nodiscard]] QString                worldFilePath() const;
		/**
		 * @brief Saves world file synchronously.
		 * @param fileName Destination world file path.
		 * @param error Optional output error message.
		 * @return `true` when save succeeds.
		 */
		bool                                 saveWorldFile(const QString &fileName, QString *error = nullptr);
		/**
		 * @brief Delivers save callbacks without blocking, then writes on the runtime thread if still current.
		 * @param fileName Destination world file path.
		 * @param isCurrent Checks whether the requesting editor remains valid and has not canceled.
		 * @param completion Receives the save result while the request remains current.
		 */
		void saveWorldFileContinuable(const QString &fileName, std::function<bool()> isCurrent,
		                              std::function<void(bool, const QString &)> completion);

		/**
		 * @brief Saves world file asynchronously.
		 * @param fileName Destination world file path.
		 * @param completion Completion callback with success flag and error text.
		 */
		void saveWorldFileAsync(const QString                             &fileName,
		                        std::function<void(bool, const QString &)> completion);
		/**
		 * @brief Sets plugins directory path.
		 * @param path Plugins directory path.
		 */
		void setPluginsDirectory(const QString &path);
		/**
		 * @brief Returns plugins directory path.
		 * @return Plugins directory path.
		 */
		[[nodiscard]] QString     pluginsDirectory() const;
		/**
		 * @brief Sets plugin-state files directory path.
		 * @param path Plugin-state files directory path.
		 */
		void                      setStateFilesDirectory(const QString &path);
		/**
		 * @brief Returns plugin-state files directory path.
		 * @return Plugin-state files directory path.
		 */
		[[nodiscard]] QString     stateFilesDirectory() const;
		/**
		 * @brief Sets last-used file-browsing directory.
		 * @param path File-browsing directory path.
		 */
		void                      setFileBrowsingDirectory(const QString &path);
		/**
		 * @brief Returns last-used file-browsing directory.
		 * @return File-browsing directory path.
		 */
		[[nodiscard]] QString     fileBrowsingDirectory() const;
		/**
		 * @brief Sets preferences database filename/path.
		 * @param path Preferences database path.
		 */
		void                      setPreferencesDatabaseName(const QString &path);
		/**
		 * @brief Returns preferences database filename/path.
		 * @return Preferences database path.
		 */
		[[nodiscard]] QString     preferencesDatabaseName() const;
		/**
		 * @brief Sets translation catalog file path.
		 * @param path Translation catalog file path.
		 */
		void                      setTranslatorFile(const QString &path);
		/**
		 * @brief Returns translation catalog file path.
		 * @return Translation catalog file path.
		 */
		[[nodiscard]] QString     translatorFile() const;
		/**
		 * @brief Sets locale identifier.
		 * @param value Locale identifier.
		 */
		void                      setLocale(const QString &value);
		/**
		 * @brief Returns locale identifier.
		 * @return Locale identifier.
		 */
		[[nodiscard]] QString     locale() const;
		/**
		 * @brief Sets configured fixed-pitch font family.
		 * @param value Fixed-pitch font family name.
		 */
		void                      setFixedPitchFont(const QString &value);
		/**
		 * @brief Returns configured fixed-pitch font family.
		 * @return Fixed-pitch font family name.
		 */
		[[nodiscard]] QString     fixedPitchFont() const;
		/**
		 * @brief Applies default world option values.
		 */
		void                      applyDefaultWorldOptions();
		/**
		 * @brief Sets runtime status message text.
		 * @param value Status message text.
		 */
		void                      setStatusMessage(const QString &value);
		/**
		 * @brief Returns runtime status message text.
		 * @return Status message text.
		 */
		[[nodiscard]] QString     statusMessage() const;
		/**
		 * @brief Sets cached word-under-mouse text for mouse-driven callbacks.
		 * @param value Word-under-mouse text.
		 * @param resolved Whether the cache reflects the current mouse position.
		 */
		void                      setWordUnderMenu(const QString &value, bool resolved = true);
		/**
		 * @brief Returns cached word-under-mouse text.
		 * @return Word-under-mouse text.
		 */
		[[nodiscard]] QString     wordUnderMenu() const;
		/**
		 * @brief Returns whether cached word-under-mouse text reflects the current mouse position.
		 * @return `true` when the cached word-under-mouse value is resolved.
		 */
		[[nodiscard]] bool        wordUnderMenuResolved() const;
		/**
		 * @brief Enables/disables incoming-packet debug.
		 * @param enabled Enable packet debug when `true`.
		 */
		void                      setDebugIncomingPackets(bool enabled);
		/**
		 * @brief Returns incoming-packet debug flag.
		 * @return Packet debug flag.
		 */
		[[nodiscard]] bool        debugIncomingPackets() const;
		/**
		 * @brief Stores last evaluated immediate-expression text.
		 * @param value Immediate-expression text.
		 */
		void                      setLastImmediateExpression(const QString &value);
		/**
		 * @brief Returns last evaluated immediate-expression text.
		 * @return Immediate-expression text.
		 */
		[[nodiscard]] QString     lastImmediateExpression() const;
		/**
		 * @brief Marks variable set dirty/clean.
		 * @param changed Dirty flag value.
		 */
		void                      setVariablesChanged(bool changed);
		/**
		 * @brief Returns variable-dirty flag.
		 * @return Variable set dirty flag.
		 */
		[[nodiscard]] bool        variablesChanged() const;
		/**
		 * @brief Marks current line as omitted from output.
		 * @param omitted Omitted flag.
		 */
		void                      setLineOmittedFromOutput(bool omitted);
		/**
		 * @brief Returns omitted-line flag.
		 * @return Omitted-line flag.
		 */
		[[nodiscard]] bool        lineOmittedFromOutput() const;
		/**
		 * @brief Pushes line to recent-line history.
		 * @param line Line text.
		 */
		void                      addRecentLine(const QString &line);
		/**
		 * @brief Returns recent-line history.
		 * @param maxCount Maximum number of lines, or `-1` for all.
		 * @return Recent-line list.
		 */
		[[nodiscard]] QStringList recentLines(int maxCount = -1) const;
		/**
		 * @brief Clears recent-line history.
		 */
		void                      clearRecentLines();
		/**
		 * @brief Sets/clears bookmark flag on output line.
		 * @param lineNumber Zero-based output line number.
		 * @param set Set bookmark when `true`, clear otherwise.
		 */
		void                      bookmarkLine(int lineNumber, bool set);
		/**
		 * @brief Sets or clears a callback line bookmark using stable deferred-playback identity.
		 * @param identity Captured line position and absolute identity.
		 * @param set Set the bookmark when `true`, clear it otherwise.
		 * @return `true` when the identified line still exists.
		 */
		bool setLuaCallbackLineBookmark(const LuaCallbackLineIdentity &identity, bool set);
		/**
		 * @brief Sets trigger-evaluation stop mode.
		 * @param mode New stop-evaluation mode.
		 */
		void setStopTriggerEvaluation(StopTriggerEvaluation mode);
		/**
		 * @brief Returns trigger-evaluation stop mode.
		 * @return Current stop-evaluation mode.
		 */
		[[nodiscard]] StopTriggerEvaluation  stopTriggerEvaluation() const;
		/**
		 * @brief Returns whether Lua scripting is available and enabled for this world.
		 * @return `true` when Lua support is compiled in and world Lua scripting is enabled.
		 */
		[[nodiscard]] bool                   luaScriptingAvailable() const;
		/**
		 * @brief Returns Lua callback engine pointer.
		 * @return Lua callback engine pointer.
		 */
		[[nodiscard]] LuaCallbackEngine     *luaCallbacks() const;
		/**
		 * @brief Returns whether terminal runtime destruction has begun.
		 * @return `true` after callback and connection lifetime cancellation starts.
		 */
		[[nodiscard]] bool                   runtimeDestructionStarted() const noexcept;
		/**
		 * @brief Ends the interactive script-reload lifetime after primary-world close is accepted.
		 *
		 * Reloads that have not started are canceled in constant time. A reload already executing on its worker
		 * finishes normally so its engine state and runtime mutation journal remain consistent.
		 */
		void                                 beginWorldSessionClose();
		/**
		 * @brief Marks a new world as awaiting acceptance of its initial Preferences.
		 * @param pending True until initial setup is accepted or discarded.
		 */
		void                                 setInitialConfigurationPending(bool pending);
		/**
		 * @brief Checks whether initial world setup is still pending.
		 * @return True while creation has not been accepted.
		 */
		bool                                 initialConfigurationPending() const;

		/**
		 * @brief Returns whether the primary world session has committed to closing.
		 * @return `true` after the primary world window's close was accepted.
		 */
		[[nodiscard]] bool                   worldSessionCloseStarted() const noexcept;
		/**
		 * @brief Returns Lua executor backend used for callback dispatch.
		 * @return Lua executor backend pointer.
		 */
		[[nodiscard]] const ILuaExecutor    *luaExecutor() const;
		/**
		 * @brief Queues a Lua callback with positional/wildcard arguments.
		 * @param engine Target Lua engine reference.
		 * @param functionName Callback function name.
		 * @param callbackEvent Runtime event that caused this routine invocation.
		 * @param args Positional callback arguments.
		 * @param wildcards Wildcard argument list.
		 * @param namedWildcards Named wildcard map.
		 * @param styleRuns Optional style-run payload.
		 * @param triggerOutputReplacesMatchedLine Whether trigger output replaces the matched line.
		 * @param triggerMatchedLineBufferIndex Buffer index of the trigger-matched line.
		 * @param triggerMatchedLineAbsoluteNumber Absolute line number of the trigger-matched line.
		 */
		[[nodiscard]] LuaBatchDispatchResult dispatchLuaStringsAndWildcards(
		    const QSharedPointer<LuaCallbackEngine> &engine, const QString &functionName,
		    LuaCallbackEvent callbackEvent, const QStringList &args, const QStringList &wildcards = {},
		    const QMap<QString, QString> &namedWildcards = {},
		    const QVector<LuaStyleRun> *styleRuns = nullptr, bool triggerOutputReplacesMatchedLine = false,
		    int triggerMatchedLineBufferIndex = 0, qint64 triggerMatchedLineAbsoluteNumber = 0) const;
		/**
		 * @brief Queues a Lua callback with positional and wildcard arguments without waiting for its result.
		 * @param engine Target Lua engine reference.
		 * @param functionName Callback function name.
		 * @param callbackEvent Runtime event that caused this routine invocation.
		 * @param args Positional callback arguments.
		 * @param wildcards Wildcard argument list.
		 * @param namedWildcards Named wildcard map.
		 * @param styleRuns Optional style-run payload.
		 * @param actionSourceOverride Optional callback-local action source, or `-1` to use runtime state.
		 * @param triggerOutputReplacesMatchedLine Whether trigger output replaces the matched line.
		 * @param triggerMatchedLineBufferIndex Buffer index of the trigger-matched line.
		 * @param triggerMatchedLineAbsoluteNumber Absolute line number of the trigger-matched line.
		 * @param completion Optional callback receiving the structured dispatch result on the runtime thread.
		 */
		void dispatchLuaStringsAndWildcardsAsync(
		    const QSharedPointer<LuaCallbackEngine> &engine, const QString &functionName,
		    LuaCallbackEvent callbackEvent, const QStringList &args, const QStringList &wildcards = {},
		    const QMap<QString, QString> &namedWildcards = {},
		    const QVector<LuaStyleRun> *styleRuns = nullptr, int actionSourceOverride = -1,
		    bool triggerOutputReplacesMatchedLine = false, int triggerMatchedLineBufferIndex = 0,
		    qint64                                                     triggerMatchedLineAbsoluteNumber = 0,
		    const std::function<void(const LuaBatchDispatchResult &)> &completion = {}) const;
		[[nodiscard]] LuaBatchDispatchResult dispatchLuaStringsAndWildcards(
		    LuaCallbackEngine *engine, const QString &functionName, LuaCallbackEvent callbackEvent,
		    const QStringList &args, const QStringList &wildcards = {},
		    const QMap<QString, QString> &namedWildcards = {},
		    const QVector<LuaStyleRun> *styleRuns = nullptr, bool triggerOutputReplacesMatchedLine = false,
		    int triggerMatchedLineBufferIndex = 0, qint64 triggerMatchedLineAbsoluteNumber = 0) const;
#ifdef QMUD_ENABLE_LUA_SCRIPTING
		/**
		 * @brief Dispatches a cross-plugin Lua call through the executor marshaling path.
		 * @param engine Target Lua engine reference.
		 * @param routine Target routine name.
		 * @param callerState Caller Lua state receiving marshaled return values.
		 * @param firstArg 1-based caller stack index of first target argument.
		 * @param callingPluginId Calling plugin id.
		 * @param snapshot Callback dispatch snapshot for read-cache seeding.
		 * @param inheritedCallbackOrigin Whether the caller belongs to a runtime callback chain.
		 * @return Structured marshaling dispatch result.
		 */
		[[nodiscard]] LuaBatchDispatchResult dispatchLuaCallPluginMarshalling(
		    const QSharedPointer<LuaCallbackEngine> &engine, const QString &routine, lua_State *callerState,
		    int firstArg, const QString &callingPluginId,
		    const QSharedPointer<const LuaCallbackSnapshot> &snapshot, bool inheritedCallbackOrigin) const;
#endif
		/**
		 * @brief Dispatches one nested plugin-broadcast recipient on the callback executor.
		 * @param engine Recipient Lua engine.
		 * @param message Broadcast message number.
		 * @param text Broadcast text.
		 * @param callingPluginId Calling plugin id.
		 * @param callingPluginName Calling plugin name.
		 * @param snapshot Callback snapshot used to seed recipient reads.
		 * @return Structured result, including a recipient suspension when it requests more data.
		 */
		[[nodiscard]] LuaBatchDispatchResult
		dispatchLuaBroadcastRecipient(const QSharedPointer<LuaCallbackEngine> &engine, long message,
		                              const QString &text, const QString &callingPluginId,
		                              const QString                                   &callingPluginName,
		                              const QSharedPointer<const LuaCallbackSnapshot> &snapshot) const;
		/**
		 * @brief Executes an immediate Lua script block on a target engine.
		 * @param engine Target Lua engine reference.
		 * @param code Lua script source.
		 * @param description Human-readable script description.
		 * @param callbackEvent Runtime event that caused this script invocation.
		 * @param styleRuns Optional style-run payload.
		 * @param hasTriggerContext Whether the script runs with trigger-line context.
		 * @param triggerOutputReplacesMatchedLine Whether trigger output replaces the matched line.
		 * @param triggerMatchedLineBufferIndex Buffer index of the trigger-matched line.
		 * @param triggerMatchedLineAbsoluteNumber Absolute line number of the trigger-matched line.
		 * @return `true` when script execution succeeded.
		 */
		[[nodiscard]] bool dispatchLuaExecuteScript(
		    const QSharedPointer<LuaCallbackEngine> &engine, const QString &code, const QString &description,
		    LuaCallbackEvent callbackEvent, const QVector<LuaStyleRun> *styleRuns = nullptr,
		    bool hasTriggerContext = false, bool triggerOutputReplacesMatchedLine = false,
		    int triggerMatchedLineBufferIndex = 0, qint64 triggerMatchedLineAbsoluteNumber = 0) const;
		/**
		 * @brief Queues a Lua script block through the callback lane without blocking the runtime thread.
		 * @param engine Target Lua engine reference.
		 * @param code Lua script source.
		 * @param description Human-readable script description.
		 * @param callbackEvent Runtime event that caused this script invocation.
		 * @param styleRuns Optional style-run payload.
		 * @param hasTriggerContext Whether the script runs with trigger-line context.
		 * @param triggerOutputReplacesMatchedLine Whether trigger output replaces the matched line.
		 * @param triggerMatchedLineBufferIndex Buffer index of the trigger-matched line.
		 * @param triggerMatchedLineAbsoluteNumber Absolute line number of the trigger-matched line.
		 * @param completion Optional completion receiving success status after runtime-side mutation flush.
		 */
		void dispatchLuaExecuteScriptAsync(
		    const QSharedPointer<LuaCallbackEngine> &engine, const QString &code, const QString &description,
		    LuaCallbackEvent callbackEvent, const QVector<LuaStyleRun> *styleRuns = nullptr,
		    bool hasTriggerContext = false, bool triggerOutputReplacesMatchedLine = false,
		    int triggerMatchedLineBufferIndex = 0, qint64 triggerMatchedLineAbsoluteNumber = 0,
		    std::function<void(bool)> completion = {}) const;
		/**
		 * @brief Returns whether any executable plugin currently exposes a callback function.
		 * @param functionName Callback function name.
		 * @return `true` when at least one executable plugin has the callback.
		 */
		[[nodiscard]] bool hasPluginCallbackRecipient(const QString &functionName);
		/**
		 * @brief Executes an immediate Lua script block on a target engine.
		 * @param engine Target Lua engine.
		 * @param code Lua script source.
		 * @param description Human-readable script description.
		 * @param callbackEvent Runtime event that caused this script invocation.
		 * @param styleRuns Optional style-run payload.
		 * @param hasTriggerContext Whether the script runs with trigger-line context.
		 * @param triggerOutputReplacesMatchedLine Whether trigger output replaces the matched line.
		 * @param triggerMatchedLineBufferIndex Buffer index of the trigger-matched line.
		 * @param triggerMatchedLineAbsoluteNumber Absolute line number of the trigger-matched line.
		 * @return `true` when script execution succeeded.
		 */
		[[nodiscard]] bool dispatchLuaExecuteScript(
		    LuaCallbackEngine *engine, const QString &code, const QString &description,
		    LuaCallbackEvent callbackEvent, const QVector<LuaStyleRun> *styleRuns = nullptr,
		    bool hasTriggerContext = false, bool triggerOutputReplacesMatchedLine = false,
		    int triggerMatchedLineBufferIndex = 0, qint64 triggerMatchedLineAbsoluteNumber = 0) const;
		/**
		 * @brief Resets and reloads the Lua state for a target engine.
		 * @param engine Target Lua engine reference.
		 * @return `true` when reload succeeded.
		 */
		[[nodiscard]] bool
		dispatchLuaResetAndLoadScript(const QSharedPointer<LuaCallbackEngine> &engine) const;
		/**
		 * @brief Resets and reloads the Lua state for a target engine.
		 * @param engine Target Lua engine.
		 * @return `true` when reload succeeded.
		 */
		[[nodiscard]] bool    dispatchLuaResetAndLoadScript(LuaCallbackEngine *engine) const;
		/**
		 * @brief Atomically replaces and resets the world Lua script through the callback lane.
		 * @param script New world Lua script source.
		 * @param allowPackage Whether Lua package loading is permitted for the new state.
		 * @param loadScript Load the replacement immediately when `true`; otherwise leave it for lazy loading.
		 * @param completion Completion receiving the replacement result after runtime mutation playback.
		 */
		void                  reloadLuaScript(QString script, bool allowPackage, bool loadScript,
		                                      std::function<void(bool)> completion = {});
		/**
		 * @brief Applies Lua package-loading restrictions.
		 * @param enablePackage Enable package access when `true`.
		 */
		void                  applyPackageRestrictions(bool enablePackage);
		/**
		 * @brief Enables/disables trace output.
		 * @param enabled Enable trace when `true`.
		 */
		void                  setTraceEnabled(bool enabled);
		/**
		 * @brief Returns trace output flag.
		 * @return Trace-enabled flag.
		 */
		[[nodiscard]] bool    traceEnabled() const;
		/**
		 * @brief Marks world document dirty/clean.
		 * @param modified Dirty flag.
		 */
		void                  setWorldFileModified(bool modified);
		/**
		 * @brief Returns world document dirty flag.
		 * @return World-file dirty flag.
		 */
		[[nodiscard]] bool    worldFileModified() const;
		/**
		 * @brief Returns low-level newline count from network stream.
		 * @return Received newline count.
		 */
		[[nodiscard]] qint64  newlinesReceived() const;
		/**
		 * @brief Sets script-file-changed flag.
		 * @param changed Script-file-changed flag.
		 */
		void                  setScriptFileChanged(bool changed);
		/**
		 * @brief Returns script-file-changed flag.
		 * @return Script-file-changed flag.
		 */
		[[nodiscard]] bool    scriptFileChanged() const;
		/**
		 * @brief Stores last command text sent to world.
		 * @param value Last command text.
		 */
		void                  setLastCommandSent(const QString &value);
		/**
		 * @brief Returns last command text sent to world.
		 * @return Last command text.
		 */
		[[nodiscard]] QString lastCommandSent() const;
		/**
		 * @brief Returns startup working directory.
		 * @return Startup directory path.
		 */
		[[nodiscard]] QString startupDirectory() const;
		/**
		 * @brief Returns the fixed QMud home captured before scripts can change the working directory.
		 * @return QMud home directory path.
		 */
		/**
		 * @brief Returns default world-files directory.
		 * @return Default world directory path.
		 */
		[[nodiscard]] QString defaultWorldDirectory() const;
		/**
		 * @brief Returns default log-files directory.
		 * @return Default log directory path.
		 */
		[[nodiscard]] QString defaultLogDirectory() const;
		/**
		 * @brief Returns whether MXP mode is active.
		 * @return `true` when MXP mode is active.
		 */
		[[nodiscard]] bool    isMxpActive() const;
		/**
		 * @brief Returns accumulated MXP error count.
		 * @return MXP error count.
		 */
		[[nodiscard]] int     mxpErrorCount() const;
		/**
		 * @brief Enables/disables output freeze.
		 * @param frozen Freeze output when `true`.
		 */
		void                  setOutputFrozen(bool frozen);
		/**
		 * @brief Returns output freeze state.
		 * @return `true` when output is frozen.
		 */
		[[nodiscard]] bool    outputFrozen() const;
		/**
		 * @brief Returns text rectangle drawing settings.
		 * @return Text rectangle settings.
		 */
		[[nodiscard]] const TextRectangleSettings &textRectangle() const;
		/**
		 * @brief Sets text rectangle drawing settings.
		 * @param settings New text rectangle settings.
		 */
		void                                       setTextRectangle(const TextRectangleSettings &settings);
		/**
		 * @brief Returns list of active UDP listener ports.
		 * @return Active UDP ports.
		 */
		[[nodiscard]] QList<int>                   udpPortList() const;
		/**
		 * @brief Returns active UDP listener owners keyed by port.
		 * @return UDP listener owner plugin ids by port.
		 */
		[[nodiscard]] QHash<int, QString>          udpListenerPluginIdsByPort() const;
		/**
		 * @brief UDP and sound utility APIs.
		 */
		/**
		 * @brief Starts UDP listener with script callback.
		 * @param pluginId Owning plugin id.
		 * @param ip Bind IP address.
		 * @param port Bind port.
		 * @param script Callback script/routine name.
		 * @return API status code.
		 */
		int        udpListen(const QString &pluginId, const QString &ip, int port, const QString &script);
		/**
		 * @brief Sends UDP payload to destination.
		 * @param ip Destination IP address.
		 * @param port Destination port.
		 * @param payload UDP payload bytes.
		 * @return API status code.
		 */
		static int udpSend(const QString &ip, int port, const QByteArray &payload);
		/**
		 * @brief Returns last received telnet subnegotiation.
		 * @return Last telnet subnegotiation payload.
		 */
		[[nodiscard]] QString lastTelnetSubnegotiation() const;
		/**
		 * @brief Plays a callback-interceptable configured sound.
		 * @param buffer Sound buffer slot index.
		 * @param fileName Sound file path.
		 * @param loop Loop playback when `true`.
		 * @param volume Playback volume.
		 * @param pan Stereo pan value.
		 * @param callerMute Live mute flag for the originating plugin, if any.
		 * @return API status code.
		 */
		int playSoundIntercepted(int buffer, const QString &fileName, bool loop, double volume, double pan,
		                         QMudSoundMuteFlag callerMute = {});
		/**
		 * @brief Plays a sound and reports the final plugin/backend status after any suspension.
		 * @param buffer Sound buffer slot index.
		 * @param fileName Sound file path.
		 * @param loop Loop playback when `true`.
		 * @param volume Finite playback volume.
		 * @param pan Finite stereo pan value.
		 * @param completion Final status consumer.
		 * @param callerMute Live mute flag for the originating plugin, if any.
		 * @return Immediate validation/dispatch status, with final status delivered to completion.
		 */
		int playSoundInterceptedWithCompletion(int buffer, const QString &fileName, bool loop, double volume,
		                                       double pan, std::function<void(int)> completion,
		                                       QMudSoundMuteFlag callerMute = {});
		/**
		 * @brief Immediately submits direct file playback without firing plugin sound callbacks.
		 * @param buffer Sound buffer slot index.
		 * @param fileName Sound file path.
		 * @param loop Loop playback when `true`.
		 * @param volume Playback volume.
		 * @param pan Stereo pan value.
		 * @param selectedBuffer Optional destination receiving the selected one-based channel on success.
		 * @param postState Optional destination receiving the immutable post-command channel state.
		 * @param callerMute Live mute flag for the originating plugin, if any.
		 * @return API status code.
		 */
		int playSoundDirect(int buffer, const QString &fileName, bool loop, double volume, double pan,
		                    int                                                 *selectedBuffer = nullptr,
		                    std::shared_ptr<const SoundEngineSession::Snapshot> *postState      = nullptr,
		                    QMudSoundMuteFlag                                    callerMute     = {}) const;
		/**
		 * @brief Selects and starts one LuaAudio-owned file play on the sound worker.
		 * @param buffer Zero for atomic automatic selection, or a fixed reserved channel.
		 * @param fileName Sound file path.
		 * @param loop Loop playback when `true`.
		 * @param volume Playback volume.
		 * @param pan Stereo pan value.
		 * @param generation LuaAudio ownership generation for completion validation.
		 * @param requireReservation Require the fixed channel to hold this generation's reservation.
		 * @param selectedBuffer Destination receiving the selected one-based channel on success.
		 * @param pitch Initial LuaAudio frequency offset in units of 100 Hz.
		 * @param postState Optional immutable post-command state destination.
		 * @param pluginMutes Live mute flags for the LuaAudio sound's source plugins.
		 * @return API status code.
		 */
		int playSoundForNativeAudio(int buffer, const QString &fileName, bool loop, double volume, double pan,
		                            quint64 generation, bool requireReservation, int *selectedBuffer,
		                            double                                               pitch     = 0.0,
		                            std::shared_ptr<const SoundEngineSession::Snapshot> *postState = nullptr,
		                            QMudSoundPluginMutes pluginMutes = {}) const;
		/**
		 * @brief Validates a delayed LuaAudio file and reserves one worker-owned channel.
		 * @param fileName Legacy QMud-home-relative or absolute-safe sound path.
		 * @param generation LuaAudio ownership generation attached to the reservation.
		 * @param volume Captured initial LuaAudio volume from zero through 100.
		 * @param pan Captured initial balance.
		 * @param pitch Captured initial frequency offset in units of 100 Hz.
		 * @param postState Optional immutable post-command state destination.
		 * @param pluginMutes Live mute flags retained for the delayed sound's source plugins.
		 * @return Selected one-based channel, or zero when none is reusable.
		 */
		[[nodiscard]] int reserveSoundBufferForNativeAudio(
		    const QString &fileName, quint64 generation, double volume = 100.0, double pan = 0.0,
		    double pitch = 0.0, std::shared_ptr<const SoundEngineSession::Snapshot> *postState = nullptr,
		    QMudSoundPluginMutes pluginMutes = {}) const;
		/**
		 * @brief Synchronously confirms or releases registry ownership after a LuaAudio play or reservation.
		 * @param buffer One-based selected channel.
		 * @param generation LuaAudio ownership generation to confirm.
		 */
		void confirmSoundBufferForNativeAudio(int buffer, quint64 generation) const;
		/**
		 * @brief Updates a LuaAudio channel only while its ownership generation remains current.
		 * @param buffer Fixed one-based channel.
		 * @param loop Loop playback when `true`.
		 * @param volume Playback volume.
		 * @param pan Stereo pan value.
		 * @param generation Expected LuaAudio ownership generation.
		 * @return API status code.
		 */
		int  updateSoundForNativeAudio(int buffer, bool loop, double volume, double pan,
		                               quint64 generation) const;
		/**
		 * @brief Applies one LuaAudio attribute to the current worker-owned generation.
		 * @param buffer One-based channel, or zero to update all active non-muted LuaAudio volumes.
		 * @param generation Expected ownership generation, or zero for global volume.
		 * @param attribute Independently controlled playback attribute.
		 * @param value Target in LuaAudio units.
		 * @param duration Slide duration in milliseconds.
		 * @param stopAtEnd Whether completing the volume slide stops playback.
		 * @param targetMode Whether a pitch target offsets its current sample-clock value.
		 * @param postState Optional immutable post-command state destination.
		 * @return API status code.
		 */
		int  setSoundAttributeForNativeAudio(
		    int buffer, quint64 generation, QMudSoundAttribute attribute, double value,
		    std::chrono::milliseconds duration = {}, bool stopAtEnd = false,
		    QMudSoundAttributeTarget targetMode = QMudSoundAttributeTarget::Absolute,
		    std::shared_ptr<const SoundEngineSession::Snapshot> *postState = nullptr) const;
		/**
		 * @brief Reads the latest worker-published LuaAudio volume without crossing a QObject thread.
		 * @param buffer One-based channel.
		 * @return Current volume in the range zero through 100.
		 */
		[[nodiscard]] double                              soundVolumeForNativeAudio(int buffer) const;
		/**
		 * @brief Captures this world's opaque playback session without retaining the runtime QObject.
		 * @return Current thread-safe sound session, or an empty pointer.
		 */
		[[nodiscard]] std::shared_ptr<SoundEngineSession> soundPlaybackSession() const;
		/**
		 * @brief Captures the originating plugin's live mute flag without entering the runtime thread.
		 * @param pluginId Canonical plugin ID, or empty for the world script.
		 * @return Live read-only flag, or an empty pointer if the plugin ID or sound session is absent.
		 */
		[[nodiscard]] QMudSoundMuteFlag                   soundPluginMuteFlag(const QString &pluginId) const;
		/**
		 * @brief Initializes or frees this world's LuaAudio state through the sound command FIFO.
		 * @param initialized Whether LuaAudio may accept playback.
		 * @param postState Optional immutable post-command state destination.
		 * @return API status code.
		 */
		int                                               setLuaAudioInitialized(
		    bool initialized, std::shared_ptr<const SoundEngineSession::Snapshot> *postState = nullptr) const;
		/**
		 * @brief Stops a LuaAudio channel only while its ownership generation remains current.
		 * @param buffer Fixed one-based channel.
		 * @param generation Expected LuaAudio ownership generation.
		 * @param postState Optional immutable post-command state destination.
		 * @return API status code.
		 */
		int stopSoundForNativeAudio(
		    int buffer, quint64 generation,
		    std::shared_ptr<const SoundEngineSession::Snapshot> *postState = nullptr) const;
		/**
		 * @brief Plays sound from memory bytes.
		 * @param buffer Sound buffer slot index.
		 * @param data Encoded audio bytes.
		 * @param loop Loop playback when `true`.
		 * @param volume Playback volume.
		 * @param pan Stereo pan value.
		 * @param selectedBuffer Optional destination receiving the selected one-based channel on success.
		 * @param postState Optional destination receiving the immutable post-command channel state.
		 * @param callerMute Live mute flag for the originating plugin, if any.
		 * @return API status code.
		 */
		int playSoundMemoryDirect(int buffer, const QByteArray &data, bool loop, double volume, double pan,
		                          int *selectedBuffer                                             = nullptr,
		                          std::shared_ptr<const SoundEngineSession::Snapshot> *postState  = nullptr,
		                          QMudSoundMuteFlag                                    callerMute = {}) const;
		/**
		 * @brief Immediately stops direct playback in one buffer or every buffer.
		 * @param buffer Sound buffer slot index.
		 * @param postState Optional destination receiving the immutable post-command channel state.
		 * @return API status code.
		 */
		int stopSoundDirect(int                                                  buffer,
		                    std::shared_ptr<const SoundEngineSession::Snapshot> *postState = nullptr) const;
		/**
		 * @brief Requests callback-interceptable cancellation of all sound playback.
		 * @return API status code.
		 */
		int cancelSoundIntercepted();
		/**
		 * @brief Returns playback status for buffer slot.
		 * @param buffer Sound buffer slot index.
		 * @return Playback status code.
		 */
		[[nodiscard]] int     soundStatus(int buffer) const;
		/**
		 * @brief Replaces this runtime's platform sound boundary for tests.
		 * @param backend Complete replacement; an empty value restores normal playback.
		 */
		void                  setSoundBackendForTest(TestSoundBackend backend);
		/**
		 * @brief Static helper APIs exposed to scripting/commands.
		 */
		/**
		 * @brief Adjusts color value using a transformation method.
		 * @param colour Input color value.
		 * @param method Adjustment method code.
		 * @return Adjusted color value.
		 */
		static long           adjustColour(long colour, short method);
		/**
		 * @brief Blends two pixels with blend mode and opacity.
		 * @param blend Blend/source colour.
		 * @param base Base/destination colour.
		 * @param mode Blend mode code.
		 * @param opacity Blend opacity.
		 * @return Blended color value.
		 */
		static long           blendPixel(long blend, long base, short mode, double opacity);
		/**
		 * @brief Applies pixel filter operation.
		 * @param pixel Input color value.
		 * @param operation Filter operation code.
		 * @param options Filter options value.
		 * @return Filtered color value.
		 */
		static long           filterPixel(long pixel, short operation, double options);
		/**
		 * @brief Encodes text as Base64.
		 * @param text Input text.
		 * @param multiLine Emit multiline Base64 when `true`.
		 * @return Base64-encoded text.
		 */
		static QString        base64Encode(const QString &text, bool multiLine);
		/**
		 * @brief Decodes Base64 text.
		 * @param text Base64 text.
		 * @return Decoded text.
		 */
		static QString        base64Decode(const QString &text);
		/**
		 * @brief Converts RGB value to canonical color name.
		 * @param colour RGB color value.
		 * @return Colour name.
		 */
		static QString        rgbColourToName(long colour);
		/**
		 * @brief Returns client version string.
		 * @return Client version string.
		 */
		static QString        clientVersionString();
		/**
		 * @brief Returns text description for error code.
		 * @param code Error/status code.
		 * @return Human-readable error description.
		 */
		static QString        errorDesc(int code);
		/**
		 * @brief Generates random fantasy-style name.
		 * @return Generated name.
		 */
		static QString        generateName();
		/**
		 * @brief Returns list of built-in internal command names.
		 * @return Internal command names.
		 */
		static QStringList    internalCommandsList();
		/**
		 * @brief Returns mapped color replacement or original.
		 * @param value Input color value.
		 * @return Mapped color value.
		 */
		[[nodiscard]] long    getMapColour(long value) const;
		/**
		 * @brief Returns mapped system color value.
		 * @param index System color index.
		 * @return RGB color value.
		 */
		static long           getSysColor(int index);
		/**
		 * @brief Returns process-wide unique numeric id.
		 * @return Unique numeric id.
		 */
		static long           getUniqueNumber();
		/**
		 * @brief Escapes plain text into regex-safe expression.
		 * @param text Plain text.
		 * @return Regex-safe text.
		 */
		static QString        makeRegularExpression(const QString &text);
		/**
		 * @brief Computes metaphone code.
		 * @param text Input text.
		 * @param length Requested metaphone length.
		 * @return Metaphone code.
		 */
		static QString        metaphone(const QString &text, int length);
		/**
		 * @brief Returns random floating-point value.
		 * @return Random number.
		 */
		static double         mtRand();
		/**
		 * @brief Loads external names source file.
		 * @param fileName Names file path.
		 * @return API status code.
		 */
		static int            readNamesFile(const QString &fileName);
		/**
		 * @brief Stores output-font metrics.
		 * @param height Output font height.
		 * @param width Output font width.
		 */
		void                  setOutputFontMetrics(int height, int width);
		/**
		 * @brief Stores input-font metrics.
		 * @param height Input font height.
		 * @param width Input font width.
		 */
		void                  setInputFontMetrics(int height, int width);
		/**
		 * @brief Returns output-font height.
		 * @return Output font height in pixels.
		 */
		[[nodiscard]] int     outputFontHeight() const;
		/**
		 * @brief Returns output-font width.
		 * @return Output font width in pixels.
		 */
		[[nodiscard]] int     outputFontWidth() const;
		/**
		 * @brief Returns input-font height.
		 * @return Input font height in pixels.
		 */
		[[nodiscard]] int     inputFontHeight() const;
		/**
		 * @brief Returns input-font width.
		 * @return Input font width in pixels.
		 */
		[[nodiscard]] int     inputFontWidth() const;
		/**
		 * @brief Sets queued-command count.
		 * @param count Queued-command count value.
		 */
		void                  setQueuedCommandCount(int count);
		/**
		 * @brief Converts color name to RGB value.
		 * @param name Colour name.
		 * @return RGB color value.
		 */
		static long           colourNameToRGB(const QString &name);
		/**
		 * @brief Sets custom note text color entry.
		 * @param index Custom color index.
		 * @param color Text color value.
		 * @return API status code.
		 */
		int                   setCustomColourText(int index, const QColor &color);
		/**
		 * @brief Sets custom note background color entry.
		 * @param index Custom color index.
		 * @param color Background color value.
		 * @return API status code.
		 */
		int                   setCustomColourBackground(int index, const QColor &color);
		/**
		 * @brief Sets custom color display name.
		 * @param index Custom color index.
		 * @param name Display name.
		 * @return API status code.
		 */
		int                   setCustomColourName(int index, const QString &name);
		/**
		 * @brief Returns custom color display name.
		 * @param index Custom color index.
		 * @return Display name.
		 */
		[[nodiscard]] QString customColourName(int index) const;
		/**
		 * @brief Returns custom note text color entry.
		 * @param index Custom color index.
		 * @return Text color RGB value.
		 */
		[[nodiscard]] long    customColourText(int index) const;
		/**
		 * @brief Returns custom note background color entry.
		 * @param index Custom color index.
		 * @return Background color RGB value.
		 */
		[[nodiscard]] long    customColourBackground(int index) const;
		/**
		 * @brief Loads world output background image.
		 * @param fileName Image file path.
		 * @param mode Draw mode code.
		 * @return API status code.
		 */
		int                   setBackgroundImage(const QString &fileName, int mode);
		/**
		 * @brief Loads world output foreground image.
		 * @param fileName Image file path.
		 * @param mode Draw mode code.
		 * @return API status code.
		 */
		int                   setForegroundImage(const QString &fileName, int mode);
		/**
		 * @brief Returns configured background image.
		 * @return Background image.
		 */
		[[nodiscard]] QImage  backgroundImage() const;
		/**
		 * @brief Returns configured foreground image.
		 * @return Foreground image.
		 */
		[[nodiscard]] QImage  foregroundImage() const;
		/**
		 * @brief Returns background image draw mode.
		 * @return Background image mode code.
		 */
		[[nodiscard]] int     backgroundImageMode() const;
		/**
		 * @brief Returns foreground image draw mode.
		 * @return Foreground image mode code.
		 */
		[[nodiscard]] int     foregroundImageMode() const;
		/**
		 * @brief Returns background image source name.
		 * @return Background image source name.
		 */
		[[nodiscard]] QString backgroundImageName() const;
		/**
		 * @brief Returns foreground image source name.
		 * @return Foreground image source name.
		 */
		[[nodiscard]] QString foregroundImageName() const;
		/**
		 * @brief Requests close of a named notepad window.
		 * @param title Notepad title.
		 * @param querySave Prompt to save when `true`.
		 * @return `true` when close is accepted.
		 */
		bool                  closeNotepad(const QString &title, bool querySave);
		/**
		 * @brief Executes debug command and returns result payload.
		 * @param command Debug command text.
		 * @return Command result payload.
		 */
		QVariant              debugCommand(const QString &command);
		/**
		 * @brief Returns queued-command count.
		 * @return Queued-command count.
		 */
		[[nodiscard]] int     queuedCommandCount() const;
		/**
		 * @brief Returns bytes received from socket.
		 * @return Received byte count.
		 */
		[[nodiscard]] qint64  bytesIn() const;
		/**
		 * @brief Returns bytes sent to socket.
		 * @return Sent byte count.
		 */
		[[nodiscard]] qint64  bytesOut() const;
		/**
		 * @brief Returns input packet counter.
		 * @return Input packet count.
		 */
		[[nodiscard]] int     inputPacketCount() const;
		/**
		 * @brief Returns output packet counter.
		 * @return Output packet count.
		 */
		[[nodiscard]] int     outputPacketCount() const;
		/**
		 * @brief Returns compressed-byte total for MCCP.
		 * @return Total compressed bytes.
		 */
		[[nodiscard]] qint64  totalCompressedBytes() const;
		/**
		 * @brief Returns uncompressed-byte total for MCCP.
		 * @return Total uncompressed bytes.
		 */
		[[nodiscard]] qint64  totalUncompressedBytes() const;
		/**
		 * @brief Returns active MCCP type code.
		 * @return MCCP type code.
		 */
		[[nodiscard]] int     mccpType() const;
		/**
		 * @brief Returns processed MXP tag count.
		 * @return MXP tag count.
		 */
		[[nodiscard]] qint64  mxpTagCount() const;
		/**
		 * @brief Returns processed MXP entity count.
		 * @return MXP entity count.
		 */
		[[nodiscard]] qint64  mxpEntityCount() const;
		/**
		 * @brief Returns custom MXP element count.
		 * @return Custom element count.
		 */
		[[nodiscard]] int     customElementCount() const;
		/**
		 * @brief Returns custom MXP entity count.
		 * @return Custom entity count.
		 */
		[[nodiscard]] int     customEntityCount() const;
		/**
		 * @brief Returns custom MXP element definitions currently known by telnet state.
		 * @return Snapshot list of custom element metadata.
		 */
		[[nodiscard]] QList<TelnetProcessor::CustomElementInfo> customMxpElements() const;
		/**
		 * @brief Replaces custom MXP element definitions in telnet state.
		 * @param elements Custom element metadata to apply.
		 */
		void setCustomMxpElements(const QList<TelnetProcessor::CustomElementInfo> &elements);
		/**
		 * @brief Returns MXP session-state flags for reload/session persistence.
		 * @return MXP session-state snapshot.
		 */
		[[nodiscard]] TelnetProcessor::MxpSessionState mxpSessionState() const;
		/**
		 * @brief Restores MXP session-state flags after reload/session restore.
		 * @param state MXP session-state snapshot.
		 */
		void                           setMxpSessionState(const TelnetProcessor::MxpSessionState &state);
		/**
		 * @brief Returns remote peer address string.
		 * @return Peer address string.
		 */
		[[nodiscard]] QString          peerAddressString() const;
		/**
		 * @brief Returns remote peer IPv4 address.
		 * @return Peer IPv4 address.
		 */
		[[nodiscard]] quint32          peerAddressV4() const;
		/**
		 * @brief Returns proxy address string.
		 * @return Proxy address string.
		 */
		[[nodiscard]] QString          proxyAddressString() const;
		/**
		 * @brief Returns proxy IPv4 address.
		 * @return Proxy IPv4 address.
		 */
		[[nodiscard]] quint32          proxyAddressV4() const;
		/**
		 * @brief Returns whether MCCP compression is active.
		 * @return `true` when compression is active.
		 */
		[[nodiscard]] bool             isCompressing() const;
		/**
		 * @brief Returns whether Pueblo mode is active.
		 * @return `true` when Pueblo mode is active.
		 */
		[[nodiscard]] bool             isPuebloActive() const;
		/**
		 * @brief Returns whether connection is in-progress.
		 * @return `true` when connecting.
		 */
		[[nodiscard]] bool             isConnecting() const;
		/**
		 * @brief Returns whether mapper capture is active.
		 * @return `true` when mapping is active.
		 */
		[[nodiscard]] bool             isMapping() const;
		/**
		 * @brief Returns mapper item count.
		 * @return Mapper item count.
		 */
		[[nodiscard]] int              mappingCount() const;
		/**
		 * @brief Returns mapper item by index.
		 * @param index Zero-based mapper item index.
		 * @return Mapper item text.
		 */
		[[nodiscard]] QString          mappingItem(int index) const;
		/**
		 * @brief Returns mapper history as string.
		 * @param omitComments Omit comment entries when `true`.
		 * @return Mapper history string.
		 */
		[[nodiscard]] QString          mappingString(bool omitComments = false) const;
		/**
		 * @brief Returns note-style bitmask.
		 * @return Note-style bitmask.
		 */
		[[nodiscard]] unsigned short   noteStyle() const;
		/**
		 * @brief Sets note-style bitmask.
		 * @param style Note-style bitmask.
		 */
		void                           setNoteStyle(unsigned short style);
		/**
		 * @brief Returns mapped color for original color.
		 * @param original Original color value.
		 * @return Mapped color value.
		 */
		[[nodiscard]] long             mapColourValue(long original) const;
		/**
		 * @brief Sets color translation mapping entry.
		 * @param original Original color value.
		 * @param replacement Replacement color value.
		 */
		void                           mapColour(long original, long replacement);
		/**
		 * @brief Returns full color translation map.
		 * @return Color translation map.
		 */
		[[nodiscard]] QMap<long, long> mapColourList() const;
		/**
		 * @brief Returns normal ANSI color by index.
		 * @param index ANSI color index.
		 * @return ANSI color value.
		 */
		[[nodiscard]] long             normalColour(int index) const;
		/**
		 * @brief Sets normal ANSI color by index.
		 * @param index ANSI color index.
		 * @param value ANSI color value.
		 */
		void                           setNormalColour(int index, long value);
		/**
		 * @brief Returns whether notes use RGB mode.
		 * @return `true` when notes are in RGB mode.
		 */
		[[nodiscard]] bool             notesInRgb() const;
		/**
		 * @brief Returns note text color index.
		 * @return Note text color index.
		 */
		[[nodiscard]] int              noteTextColour() const;
		/**
		 * @brief Sets note text color index.
		 * @param value Note text color index.
		 */
		void                           setNoteTextColour(int value);
		/**
		 * @brief Returns note foreground RGB value.
		 * @return Note foreground color.
		 */
		[[nodiscard]] long             noteColourFore() const;
		/**
		 * @brief Returns note background RGB value.
		 * @return Note background color.
		 */
		[[nodiscard]] long             noteColourBack() const;
		/**
		 * @brief Sets note foreground RGB value.
		 * @param value Note foreground color.
		 */
		void                           setNoteColourFore(long value);
		/**
		 * @brief Sets note background RGB value.
		 * @param value Note background color.
		 */
		void                           setNoteColourBack(long value);
		/**
		 * @brief Completes one trigger-evaluation pass and publishes its aggregate statistics.
		 * @param ns Trigger duration in nanoseconds.
		 */
		void                           finishTriggerEvaluation(qint64 ns);
		/**
		 * @brief Completes one alias-evaluation slice and publishes its aggregate statistics.
		 * @param ns Alias duration in nanoseconds.
		 */
		void                           finishAliasEvaluationSlice(qint64 ns);
		/**
		 * @brief Returns cumulative trigger execution time.
		 * @return Trigger execution time in seconds.
		 */
		[[nodiscard]] double           triggerTimeSeconds() const;
		/**
		 * @brief Returns cumulative alias execution time.
		 * @return Alias execution time in seconds.
		 */
		[[nodiscard]] double           aliasTimeSeconds() const;
		/**
		 * @brief Returns mapper reverse-step filtering flag.
		 * @return `true` when reverse-step filtering is enabled.
		 */
		[[nodiscard]] bool             removeMapReverses() const;
		/**
		 * @brief Enables/disables mapper reverse-step filtering.
		 * @param enabled Enable filtering when `true`.
		 */
		void                           setRemoveMapReverses(bool enabled);
		/**
		 * @brief Applies the configured initial frozen state to presentations attached during startup.
		 *
		 * The state is broadcast once, after restored output and the startup banner are presented and before
		 * startup plugins are installed. Presentations attached later retain their normal unfrozen default.
		 */
		void                           applyInitialStartPausedState();
		/**
		 * @brief Fires OnPluginWorldConnect callbacks.
		 */
		void                           fireWorldConnectHandlers();
		/**
		 * @brief Fires OnPluginWorldDisconnect callbacks.
		 */
		void                           fireWorldDisconnectHandlers(std::function<void(bool)> completion = {});
		/**
		 * @brief Fires OnPluginWorldOpen callbacks.
		 */
		void                           fireWorldOpenHandlers();
		/**
		 * @brief Fires OnPluginWorldClose callbacks.
		 */
		void                           fireWorldCloseHandlers();
		/**
		 * @brief Fires OnPluginWorldSave callbacks.
		 */
		void                           fireWorldSaveHandlers();
		/**
		 * @brief Fires world-save callbacks without blocking callback completion delivery.
		 * @param completion Completion receiving whether callback delivery was canceled.
		 */
		void                           fireWorldSaveHandlersContinuable(std::function<void(bool)> completion);
		/**
		 * @brief Fires OnPluginWorldGetFocus callbacks.
		 */
		void                           fireWorldGetFocusHandlers();
		/**
		 * @brief Fires OnPluginWorldLoseFocus callbacks.
		 */
		void                           fireWorldLoseFocusHandlers();
		/**
		 * @brief Records and emits MXP error.
		 * @param level Error severity level.
		 * @param messageNumber MXP message id.
		 * @param message Error text.
		 */
		void                           mxpError(int level, long messageNumber, const QString &message);
		/**
		 * @brief Sends text to world socket.
		 * @param text Text to send.
		 * @param addNewline Append newline when `true`.
		 */
		void                           sendText(const QString &text, bool addNewline = true);
		/**
		 * @brief Emits plain output text to view.
		 * @param text Output text.
		 * @param note Emit as note when `true`.
		 * @param newLine Append newline when `true`.
		 */
		void                           outputText(const QString &text, bool note, bool newLine);
		/**
		 * @brief Emits styled output text.
		 * @param text Output text.
		 * @param spans Style spans.
		 * @param note Emit as note when `true`.
		 * @param newLine Append newline when `true`.
		 */
		void outputStyledText(const QString &text, const QVector<StyleSpan> &spans, bool note, bool newLine);
		/**
		 * @brief Applies output-display wrapping policy to local command echo text.
		 *
		 * Uses the same effective column constraints as world output (including NAWS
		 * width when enabled) so echoed input aligns with server-side wrapping.
		 *
		 * @param text Echo text to normalize in-place.
		 * @param spans Optional echo style spans, normalized in-place.
		 * @param appendToCurrentLine When `true`, account for existing prompt width on
		 * the current line for first-line echo wrapping and reopen that exact presented line.
		 * @return `true` when the presented line's hard return was reopened.
		 */
		[[nodiscard]] bool prepareInputEchoForDisplay(QString &text, QVector<StyleSpan> &spans,
		                                              bool appendToCurrentLine);
		/**
		 * @brief Sends command through runtime command pipeline.
		 * @param text Command text.
		 * @param echo Echo command when `true`.
		 * @param queue Queue command when `true`.
		 * @param log Log command when `true`.
		 * @param history Add command to history when `true`.
		 * @param immediate Send as immediate when `true`.
		 * @return API status code.
		 */
		[[nodiscard]] int  sendCommand(const QString &text, bool echo, bool queue, bool log, bool history,
		                               bool immediate) const;
		/**
		 * @brief Sends direct trigger-script command text with priority over queued movement.
		 * @param text Command text.
		 * @param echo Echo command when `true`.
		 * @param queue Queue command when `true`.
		 * @param log Log command when `true`.
		 * @param history Add command to history when `true`.
		 * @return API status code.
		 */
		[[nodiscard]] int sendCommandWithTriggerPriority(const QString &text, bool echo, bool queue, bool log,
		                                                 bool history) const;
		/**
		 * @brief Command-processor bridge, accelerators, and plugin callbacks.
		 */
		/**
		 * @brief Logs outgoing input command line.
		 * @param text Command text.
		 */
		void              logInputCommand(const QString &text) const;
		/**
		 * @brief Executes command bound to accelerator id.
		 * @param commandId Accelerator command id.
		 * @param keyLabel Optional key label text.
		 * @return `true` when a command was executed.
		 */
		bool              executeAcceleratorCommand(int commandId, const QString &keyLabel = QString());
		/**
		 * @brief Enables/disables command echo suppression.
		 * @param enabled Enable no-echo command mode when `true`.
		 */
		void              setNoCommandEcho(bool enabled) const;
		/**
		 * @brief Returns command echo suppression state.
		 * @return `true` when command echo is suppressed.
		 */
		[[nodiscard]] bool noCommandEcho() const;
		/**
		 * @brief Syncs chat-listening state with preferences.
		 */
		void               syncChatAcceptCallsWithPreferences();
		/**
		 * @brief Binds runtime command processor instance.
		 * @param processor Command processor pointer.
		 */
		void               setCommandProcessor(WorldCommandProcessor *processor);
		/**
		 * @brief Clears the runtime command processor when it still matches the supplied owner.
		 * @param processor Processor being detached from its world window.
		 */
		void               clearCommandProcessor(const WorldCommandProcessor *processor);
		/**
		 * @brief Re-applies runtime options into command processor.
		 */
		void               refreshCommandProcessorOptions() const;
		/**
		 * @brief Snapshot of command window and output-selection state used by Lua query APIs.
		 */
		using CommandUiSnapshot = LuaCallbackCommandUiSnapshotState;
		/**
		 * @brief Coherent display extent and scale state for absolute miniwindow constraints.
		 */
		struct MiniWindowGeometryConstraintSnapshot
		{
				int    displayClientHeight{0};
				int    displayClientWidth{0};
				double scaleXOver{1.0};
				double scaleYOver{1.0};
				double scaleXUnder{1.0};
				double scaleYUnder{1.0};
		};
		/**
		 * @brief Snapshot of commonly-read runtime counters used by Lua query APIs.
		 */
		using RuntimeCountersSnapshot = LuaCallbackRuntimeCountersSnapshotState;
		/**
		 * @brief Captures ingress-owned values at one completed-line emission boundary.
		 * @return Event-time values to retain across asynchronous line processing.
		 */
		[[nodiscard]] LuaCallbackIncomingLineObservation captureIncomingLineLuaObservation() const;
		/**
		 * @brief Prepares the fixed recipient roster for one OnPluginSent event.
		 * @param text Command text supplied to plugins without its trailing newline.
		 * @return Prepared callback request whose full runtime snapshot is captured at dispatch.
		 */
		[[nodiscard]] LuaBatchDispatchRequest            preparePluginSentDispatch(const QString &text);
		/**
		 * @brief Snapshot row for one accelerator mapping used by Lua query APIs.
		 */
		struct AcceleratorSnapshot
		{
				qint64  key{0};
				int     commandId{-1};
				QString text;
				int     sendTo{0};
		};
		/**
		 * @brief Captures command window and output-selection state in one owner-thread snapshot.
		 * @param includeHistory When `true`, includes command history in the snapshot.
		 * @param includeFrameData When `true`, includes frame/main-window derived geometry and toolbar state.
		 * @param allowSelectedWordHitTest When `true`, may hit-test the active output view to resolve
		 *        the legacy selected-word value.
		 * @return Captured command/output UI snapshot.
		 */
		[[nodiscard]] CommandUiSnapshot commandUiSnapshot(bool includeHistory           = true,
		                                                  bool includeFrameData         = true,
		                                                  bool allowSelectedWordHitTest = true) const;
		/**
		 * @brief Synchronizes and captures both miniwindow layers' current constraint scales.
		 * @return Client dimensions and matching over/under absolute scales from one coherent layout state.
		 */
		[[nodiscard]] MiniWindowGeometryConstraintSnapshot miniWindowGeometryConstraintSnapshot() const;
		/**
		 * @brief Captures runtime byte/line counters in one owner-thread snapshot.
		 * @param includeStrings When `true`, includes string-valued runtime metadata fields.
		 * @return Captured runtime counters snapshot.
		 */
		[[nodiscard]] RuntimeCountersSnapshot runtimeCountersSnapshot(bool includeStrings = true) const;
		/**
		 * @brief Returns current queued command list.
		 * @return Queued command list.
		 */
		[[nodiscard]] QStringList             queuedCommands() const;
		/**
		 * @brief Returns current command-window input text.
		 * @return Current input text, or empty when no view is attached.
		 */
		[[nodiscard]] QString                 commandInputText() const;
		/**
		 * @brief Returns command history snapshot from the command window.
		 * @return Command history entries, oldest-first.
		 */
		[[nodiscard]] QStringList             commandHistorySnapshot() const;
		/**
		 * @brief Returns output selection end column.
		 * @return Selection end column, or `0` when unavailable.
		 */
		[[nodiscard]] int                     outputSelectionEndColumn() const;
		/**
		 * @brief Returns output selection end line.
		 * @return Selection end line, or `0` when unavailable.
		 */
		[[nodiscard]] int                     outputSelectionEndLine() const;
		/**
		 * @brief Returns output selection start column.
		 * @return Selection start column, or `0` when unavailable.
		 */
		[[nodiscard]] int                     outputSelectionStartColumn() const;
		/**
		 * @brief Returns output selection start line.
		 * @return Selection start line, or `0` when unavailable.
		 */
		[[nodiscard]] int                     outputSelectionStartLine() const;
		/**
		 * @brief Allocates next dynamic accelerator command id.
		 * @return Newly allocated command id.
		 */
		int                                   allocateAcceleratorCommand();
		/**
		 * @brief Registers accelerator binding.
		 * @param key Accelerator key value.
		 * @param commandId Accelerator command id.
		 * @param entry Accelerator metadata entry.
		 */
		void               registerAccelerator(qint64 key, int commandId, const AcceleratorEntry &entry);
		/**
		 * @brief Removes accelerator binding by key.
		 * @param key Accelerator key value.
		 */
		void               removeAccelerator(qint64 key);
		/**
		 * @brief Resolves command id for accelerator key.
		 * @param key Accelerator key value.
		 * @return Command id, or `-1` when unbound.
		 */
		[[nodiscard]] int  acceleratorCommandForKey(qint64 key) const;
		/**
		 * @brief Returns whether command id has accelerator binding.
		 * @param commandId Accelerator command id.
		 * @return `true` when binding exists.
		 */
		[[nodiscard]] bool hasAccelerator(int commandId) const;
		/**
		 * @brief Returns accelerator entry for command id.
		 * @param commandId Accelerator command id.
		 * @return Accelerator entry pointer, or `nullptr`.
		 */
		[[nodiscard]] const AcceleratorEntry      *acceleratorEntryForCommand(int commandId) const;
		/**
		 * @brief Returns all registered accelerator keys.
		 * @return Registered accelerator keys.
		 */
		[[nodiscard]] QVector<qint64>              acceleratorKeys() const;
		/**
		 * @brief Returns accelerator mappings as one owner-thread snapshot list.
		 * @return Accelerator snapshot list.
		 */
		[[nodiscard]] QVector<AcceleratorSnapshot> acceleratorSnapshot() const;
		/**
		 * @brief Returns text payload for accelerator command.
		 * @param commandId Accelerator command id.
		 * @return Accelerator command text.
		 */
		[[nodiscard]] QString                      acceleratorCommandText(int commandId) const;
		/**
		 * @brief Returns send-target mode for accelerator command.
		 * @param commandId Accelerator command id.
		 * @return Send-target mode code.
		 */
		[[nodiscard]] int                          acceleratorSendTarget(int commandId) const;
		/**
		 * @brief Returns plugin id that owns accelerator command.
		 * @param commandId Accelerator command id.
		 * @return Owning plugin id.
		 */
		[[nodiscard]] QString                      acceleratorPluginId(int commandId) const;
		/**
		 * @brief Fires plugin command callback chain.
		 * @param text Command text.
		 * @return `true` when processing should continue.
		 */
		bool                                       firePluginCommand(const QString &text);
		/**
		 * @brief Dispatches OnPluginCommand and suspends its caller when the callback lane is occupied.
		 * @param text Command text supplied to plugins.
		 * @param continuationFactory Lazy factory for the caller-specific suspended state.
		 * @return Inline callback result or a unique continuation ticket.
		 */
		LuaCallbackContinuationDispatchResult
		     firePluginCommandContinuable(const QString                        &text,
			                              LuaCallbackResultContinuationFactory &continuationFactory);
		/**
		 * @brief Fires plugin command-changed callback chain.
		 */
		void firePluginCommandChanged();
		/**
		 * @brief Fires plugin send callback chain.
		 * @param text Outgoing text.
		 * @return `true` when processing should continue.
		 */
		bool firePluginSend(const QString &text);
		/**
		 * @brief Dispatches OnPluginSend and suspends its caller when the callback lane is occupied.
		 * @param text Outbound command text supplied to plugins.
		 * @param continuationFactory Lazy factory for the caller-specific suspended state.
		 * @return Inline callback result or a unique continuation ticket.
		 */
		LuaCallbackContinuationDispatchResult
		     firePluginSendContinuable(const QString                        &text,
			                           LuaCallbackResultContinuationFactory &continuationFactory);
		/**
		 * @brief Fires plugin command-entered transform callback.
		 * @param text Command text, possibly modified in place.
		 */
		void firePluginCommandEntered(QString &text);
		/**
		 * @brief Dispatches the OnPluginCommandEntered transform with suspendable caller state.
		 * @param text Command text supplied to plugins.
		 * @param continuationFactory Lazy factory for the caller-specific suspended state.
		 * @return Inline transformed result or a unique continuation ticket.
		 */
		LuaCallbackContinuationDispatchResult
		     firePluginCommandEnteredContinuable(const QString                        &text,
			                                     LuaCallbackResultContinuationFactory &continuationFactory);
		/**
		 * @brief Fires plugin tab-complete transform callback.
		 * @param text Completion text, possibly modified in place.
		 */
		void firePluginTabComplete(QString &text);
		/**
		 * @brief Dispatches OnPluginLineReceived with suspendable caller state.
		 * @param text Received line text.
		 * @param continuationFactory Lazy factory for the caller-specific suspended state.
		 * @return Inline callback result or a unique continuation ticket.
		 */
		LuaCallbackContinuationDispatchResult
		     firePluginLineReceivedContinuable(const QString                        &text,
			                                   LuaCallbackResultContinuationFactory &continuationFactory);
		/**
		 * @brief Fires plugin play-sound callback chain.
		 * @param sound Sound identifier or path.
		 * @return `true` when default handling should continue.
		 */
		bool firePluginPlaySound(const QString &sound);
		/**
		 * @brief Fires plugin trace callback chain.
		 * @param message Trace message text.
		 * @return `true` when trace should be emitted.
		 */
		bool firePluginTrace(const QString &message);
		/**
		 * @brief Emits a trace message after its plugin handling decision is available.
		 * @param message Trace message text without the `TRACE:` prefix.
		 */
		void emitTrace(const QString &message);
		/**
		 * @brief Fires plugin screen-draw callback.
		 * @param type Draw event type.
		 * @param log Log flag value.
		 * @param text Draw payload text.
		 */
		void firePluginScreendraw(int type, int log, const QString &text);
		/**
		 * @brief Fires plugin periodic tick callback.
		 */
		void firePluginTick();
		/**
		 * @brief Fires plugin sent-line callback.
		 * @param text Sent line text.
		 */
		void firePluginSent(const QString &text);
		/**
		 * @brief Dispatches OnPluginSent and resumes its caller after every recipient completes.
		 * @param request Prepared OnPluginSent request captured before the socket write.
		 * @param continuationFactory Lazy factory for the caller-specific suspended state.
		 * @return Inline callback result or a unique continuation ticket.
		 */
		LuaCallbackContinuationDispatchResult
		     firePluginSentContinuable(const LuaBatchDispatchRequest        &request,
			                           LuaCallbackResultContinuationFactory &continuationFactory);
		/**
		 * @brief Fires plugin partial-line callback.
		 * @param text Partial line text.
		 */
		void firePluginPartialLine(const QString &text);
		/**
		 * @brief Dispatches miniwindow mouse-move notification.
		 * @param x Mouse x coordinate.
		 * @param y Mouse y coordinate.
		 * @param windowName Miniwindow name.
		 * @param windowAddHotspotReentryBlocked Preserve WindowAddHotspot's add-induced callback guard.
		 */
		void notifyMiniWindowMouseMoved(int x, int y, const QString &windowName,
		                                bool windowAddHotspotReentryBlocked = false);
		/**
		 * @brief Dispatches output-resized notification.
		 */
		void notifyWorldOutputResized();
		/**
		 * @brief Refreshes NAWS window size without firing resize callbacks.
		 */
		void refreshNawsWindowSize();
		/**
		 * @brief Coalesces a NAWS geometry refresh onto the runtime event loop.
		 */
		void requestNawsWindowSizeRefresh();
		/**
		 * @brief Dispatches draw-output-window notification.
		 * @param firstLine First visible line index.
		 * @param offset Pixel offset.
		 * @param completion Optional callback invoked after every recipient has completed.
		 */
		void notifyDrawOutputWindow(int firstLine, int offset, std::function<void()> completion = {});
		/**
		 * @brief Returns whether a draw-output callback is currently executing.
		 * @return `true` while callback-caused draw notifications must be suppressed.
		 */
		[[nodiscard]] bool drawOutputWindowCallbackActive() const;
		/**
		 * @brief Returns script-error output suppression flag.
		 * @return `true` when script errors are suppressed from world output.
		 */
		[[nodiscard]] bool suppressScriptErrorOutputToWorld() const;
		/**
		 * @brief Returns draw-output notification count.
		 * @return Output-window redraw count.
		 */
		[[nodiscard]] int  outputWindowRedrawCount() const;
		/**
		 * @brief Dispatches output-selection-changed notification.
		 */
		void               notifyOutputSelectionChanged();
		/**
		 * @brief Reloads plugin by id.
		 * @param pluginId Plugin id.
		 * @param error Optional output error message.
		 * @return API status code.
		 */
		int                reloadPlugin(const QString &pluginId, QString *error = nullptr);
		/**
		 * @brief Starts MXP mode state.
		 */
		void               mxpStartUp();
		/**
		 * @brief Stops MXP mode state.
		 */
		void               mxpShutDown();
		/**
		 * @brief Dispatches world and plugin MXP lifecycle callbacks in order without blocking.
		 * @param starting Dispatch start callbacks when `true`, stop callbacks otherwise.
		 */
		void               dispatchMxpLifecycleCallbacksContinuable(bool starting);
		/**
		 * @brief Resets MXP runtime state.
		 */
		void               resetMxp();
		/**
		 * @brief Clears open/custom MXP tag state.
		 */
		void               resetMxpTags();
		/**
		 * @brief Clears cached host/proxy IP state.
		 */
		void               resetIpCache();
		/**
		 * @brief Recomputes and resets all timers.
		 */
		void               resetAllTimers();
		/**
		 * @brief Returns whether IP cache currently exists.
		 * @return `true` when cached IP information is available.
		 */
		[[nodiscard]] bool hasCachedIp() const;
		/**
		 * @brief MXP state and logging APIs.
		 */
		/**
		 * @brief Returns built-in MXP element definition count.
		 * @return Built-in MXP element count.
		 */
		static int         mxpBuiltinElementCount();
		/**
		 * @brief Returns built-in MXP entity definition count.
		 * @return Built-in MXP entity count.
		 */
		static int         mxpBuiltinEntityCount();
		/**
		 * @brief Returns currently open MXP tag count.
		 * @return Open MXP tag count.
		 */
		[[nodiscard]] int  mxpOpenTagCount() const;
		/**
		 * @brief Opens log file.
		 * @param logFileName Log file path.
		 * @param append Append when `true`, truncate otherwise.
		 * @return API status code.
		 */
		int                openLog(const QString &logFileName, bool append);
		/**
		 * @brief Collects logging diagnostics during a synchronous owning-thread operation.
		 *
		 * The scope must end before suspending or delivering GUI events. Nested scopes restore their predecessor.
		 */
		class LogDiagnosticScope
		{
			public:
				/**
				 * @brief Redirects this runtime's logging diagnostics into the supplied list.
				 * @param runtime Runtime whose logging operations are being applied.
				 * @param diagnostics Messages retained in occurrence order.
				 */
				LogDiagnosticScope(WorldRuntime &runtime, QStringList &diagnostics);
				/**
				 * @brief Restores the previous diagnostic destination on scope exit.
				 */
				~LogDiagnosticScope();
				Q_DISABLE_COPY_MOVE(LogDiagnosticScope)
			private:
				QPointer<WorldRuntime> m_runtime;
				QStringList           *m_previous;
		};
		/**
		 * @brief Closes active log file.
		 * @return API status code.
		 */
		int                   closeLog();
		/**
		 * @brief Writes raw bytes to log file.
		 * @param bytes Bytes to write.
		 * @return API status code.
		 */
		int                   writeLog(const QByteArray &bytes);
		/**
		 * @brief Writes text to log file.
		 * @param text Text to write.
		 * @return API status code.
		 */
		int                   writeLog(const QString &text);
		/**
		 * @brief Writes HTML-escaped text with the supplied output style spans to the active log.
		 * @param text Text covered sequentially by @p spans.
		 * @param spans Output style spans to serialize as HTML colors and underlining.
		 * @return API status code.
		 */
		int                   writeStyledHtmlLogText(const QString &text, const QVector<StyleSpan> &spans);
		/**
		 * @brief Flushes log file buffers.
		 * @return API status code.
		 */
		int                   flushLog();
		/**
		 * @brief Returns whether log file is open.
		 * @return `true` when log is open.
		 */
		[[nodiscard]] bool    isLogOpen() const;
		/**
		 * @brief Returns active log filename.
		 * @return Log file path.
		 */
		[[nodiscard]] QString logFileName() const;
		/**
		 * @brief Returns current log file offset.
		 * @return Log file position in bytes.
		 */
		[[nodiscard]] qint64  logFilePosition() const;
		/**
		 * @brief Formats time with world settings.
		 * @param time Time value.
		 * @param format Format string.
		 * @param fixHtml Escape/adjust HTML-sensitive output when `true`.
		 * @return Formatted time text.
		 */
		[[nodiscard]] QString formatTime(const QDateTime &time, const QString &format, bool fixHtml) const;
		/**
		 * @brief Sets default world directory.
		 * @param path Default world directory path.
		 */
		void                  setDefaultWorldDirectory(const QString &path);
		/**
		 * @brief Sets default log directory.
		 * @param path Default log directory path.
		 */
		void                  setDefaultLogDirectory(const QString &path);
		/**
		 * @brief Sets startup directory.
		 * @param path Startup directory path.
		 */
		void                  setStartupDirectory(const QString &path);
		/**
		 * @brief Configures native MSP availability and withdraws negotiated MSP when sound becomes unavailable.
		 * @param available Whether application sound support is available for this execution.
		 */
		void                  setSoundAvailable(bool available);
		/**
		 * @brief Applies an accepted world-preference sound-directory change to the active sound session.
		 */
		void                  updateWorldSoundDirectory() const;
		/**
		 * @brief Registers this world with the process-wide sound engine.
		 * @param engine Application-owned sound engine that outlives this runtime.
		 */
		void                  attachSoundEngine(SoundEngine *engine);
		/**
		 * @brief Closes this world's sound session and removes engine callbacks.
		 */
		void                  detachSoundEngine();
		/**
		 * @brief Sets world window title override.
		 * @param title Window title text.
		 */
		void                  setWindowTitleOverride(const QString &title);
		/**
		 * @brief Returns world window title override.
		 * @return World window title override.
		 */
		[[nodiscard]] QString windowTitleOverride() const;
		/**
		 * @brief Sets main window title override.
		 * @param title Main window title text.
		 */
		void                  setMainTitleOverride(const QString &title);
		/**
		 * @brief Returns main window title override.
		 * @return Main window title override.
		 */
		[[nodiscard]] QString mainTitleOverride() const;

	signals:
		/**
		 * @brief Announces a change in whether initial world setup is pending.
		 * @param pending True while the world is still being configured.
		 */
		void initialConfigurationPendingChanged(bool pending);
		/**
		 * @brief Announces accepted session closure before bound editors lose their runtime or view.
		 */
		void worldSessionClosing();
		/**
		 * @brief Announces an imminent append to native GMCP history.
		 */
		void gmcpHistoryAboutToAppend();
		/**
		 * @brief Reports a completed append to native GMCP history.
		 */
		void gmcpHistoryAppended();
		/**
		 * @brief Announces removal from native GMCP history.
		 * @param first First oldest-first record index.
		 * @param last Last oldest-first record index.
		 */
		void gmcpHistoryAboutToRemove(int first, int last);
		/**
		 * @brief Reports a completed removal from native GMCP history.
		 */
		void gmcpHistoryRemoved();
		/**
		 * @brief Reports a GMCP history or publication change.
		 */
		void gmcpChanged();
		/**
		 * @brief Reports a measured GMCP RTT or -1 when no measurement exists.
		 * @param milliseconds Latest measured round-trip duration.
		 */
		void gmcpRoundTripChanged(qint64 milliseconds);
		/**
		 * @brief Announces a change to persistent world merge overrides.
		 */
		void gmcpMergePoliciesChanged();
		/**
		 * @brief Reports a received package and its exact immutable publication version.
		 * @param record Published version observed with the message.
		 * @param message Received native message.
		 */
		void gmcpPackageReceived(const QMudGmcp::Record                         &record,
		                         const std::shared_ptr<const QMudGmcp::Message> &message);
		/**
		 * @brief Reports a change to the selected native-handler mode or its preconnection availability.
		 */
		void nativeGmcpAvailabilityChanged();

		/**
		 * @brief Emitted when registered accelerator keys change.
		 */
		void acceleratorsChanged();
		/**
		 * @brief Emitted when full line text arrives.
		 * @param line Incoming line text.
		 */
		void incomingLineReceived(const QString &line);
		/**
		 * @brief Emitted when full styled line arrives.
		 * @param line Incoming line text.
		 * @param spans Style spans.
		 * @param partialLineRevision Stable identity of the partial line completed by this line.
		 * @param serverSideWrapActive Whether NAWS governed wrapping when this logical line began.
		 */
		void incomingStyledLineReceived(const QString &line, const QVector<WorldRuntime::StyleSpan> &spans,
		                                quint64 partialLineRevision, bool serverSideWrapActive);
		/**
		 * @brief Emitted when styled partial line arrives.
		 * @param line Partial line text.
		 * @param spans Style spans.
		 * @param partialLineRevision Stable identity of the partial line update.
		 * @param serverSideWrapActive Whether NAWS governed wrapping when this logical line began.
		 */
		void incomingStyledLinePartialReceived(const QString                          &line,
		                                       const QVector<WorldRuntime::StyleSpan> &spans,
		                                       quint64 partialLineRevision, bool serverSideWrapActive);
		/**
		 * @brief Emitted for one runtime output presentation mutation.
		 * @param mutation Mutation description valid for the duration of direct delivery.
		 */
		void
		outputPresentationMutationAvailable(const WorldRuntime::OutputPresentationMutation &mutation) const;
		/**
		 * @brief Emitted synchronously after the shared logical output model commits one render delta.
		 */
		void outputRenderDeltaCommitted() const;
		/**
		 * @brief Announces settled incoming work and the presentation requests it actually produced.
		 * @param outputRequested Whether the settled prefix requested output presentation.
		 * @param miniWindowsRequested Whether it requested graphics or miniwindow presentation.
		 * @param drawRequested Whether it accepted an explicit draw notification request.
		 */
		void incomingPresentationReady(bool outputRequested, bool miniWindowsRequested, bool drawRequested);
		/**
		 * @brief Emitted when the outermost output presentation batch begins.
		 * @param suppressDrawNotifications Whether draw callback notifications are suppressed.
		 */
		void outputPresentationMutationBatchBegan(bool suppressDrawNotifications);
		/**
		 * @brief Emitted after the outermost output presentation batch flushes.
		 */
		void outputPresentationMutationBatchEnded();
		/**
		 * @brief Emitted when the shared partial-line presentation changes.
		 * @param text Rendered partial-line text.
		 * @param spans Rendered partial-line styles.
		 * @param partialLineRevision Stable identity of the presented partial line.
		 */
		void partialOutputPresentationUpdated(const QString                          &text,
		                                      const QVector<WorldRuntime::StyleSpan> &spans,
		                                      quint64                                 partialLineRevision);
		/**
		 * @brief Emitted when the shared partial-line presentation is cleared.
		 */
		void partialOutputPresentationCleared();
		/**
		 * @brief Emitted when a presented partial line acquires its stable runtime-line identity.
		 * @param partialLineRevision Stable identity of the presented partial line.
		 * @param runtimeLineNumber Stable reserved runtime line number.
		 */
		void partialOutputPresentationReserved(quint64 partialLineRevision, qint64 runtimeLineNumber);
		/**
		 * @brief Emitted when the shared partial-line presentation becomes a runtime line.
		 * @param partialLineRevision Stable identity of the completed partial line.
		 * @param runtimeLineNumber Stable completed runtime line number.
		 */
		void partialOutputPresentationCompleted(quint64 partialLineRevision, qint64 runtimeLineNumber);
		/**
		 * @brief Requests the one-shot startup output freeze state in every currently attached presentation.
		 * @param frozen Whether startup presentations should be frozen.
		 */
		void initialOutputFreezeStateRequested(bool frozen);
		/**
		 * @brief Requests that every attached view apply current runtime settings.
		 * @param allowOutputRebuild Whether output presentation may be rebuilt.
		 */
		void runtimeSettingsApplicationRequested(bool allowOutputRebuild) const;
		/**
		 * @brief Requests alpha-option presentation effects in every attached view.
		 * @param key Canonical alpha-option key.
		 * @param flags Authoritative alpha-option metadata flags.
		 */
		void alphaWorldOptionPresentationRequested(const QString &key, int flags) const;
		/**
		 * @brief Requests bound numeric-option presentation state in every attached view.
		 * @param binding Presentation binding to apply.
		 * @param value Stored numeric option value.
		 */
		void numericWorldOptionPresentationRequested(WorldNumericOptionBinding binding,
		                                             long long                 value) const;
		/**
		 * @brief Reports that effective NAWS negotiation state changed.
		 */
		void nawsNegotiationStateChanged() const;
		/**
		 * @brief Requests flag-driven numeric-option presentation effects in every attached view.
		 * @param key Canonical numeric-option key.
		 * @param flags Authoritative numeric-option metadata flags.
		 * @param binding Presentation binding already applied for the option.
		 */
		void numericWorldOptionFlagsPresentationRequested(const QString &key, int flags,
		                                                  WorldNumericOptionBinding binding) const;
		/**
		 * @brief Reports draw-output callback activity to every attached view.
		 * @param active Whether a draw-output callback is outstanding.
		 */
		void drawOutputWindowCallbackActivityChanged(bool active);
		/**
		 * @brief Requests a visible semantic repaint after plugin installation.
		 */
		void visibleOutputPresentationRepaintRequested();
		/**
		 * @brief Emitted to append plain output.
		 * @param text Output text.
		 * @param newLine Append newline when `true`.
		 * @param note Emit as note when `true`.
		 */
		void outputRequested(const QString &text, bool newLine, bool note);
		/**
		 * @brief Emitted to append styled output.
		 * @param text Output text.
		 * @param spans Style spans.
		 * @param newLine Append newline when `true`.
		 * @param note Emit as note when `true`.
		 */
		void outputStyledRequested(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
		                           bool newLine, bool note);
		/**
		 * @brief Emitted when log open state changes.
		 * @param open New log-open state.
		 */
		void logStateChanged(bool open);
		/**
		 * @brief Emitted for MXP debug trace.
		 * @param title Debug message title.
		 * @param message Debug message text.
		 */
		void mxpDebugMessage(const QString &title, const QString &message);
		/**
		 * @brief Emitted when socket error occurs.
		 * @param message Error text.
		 */
		void socketError(const QString &message);
		/**
		 * @brief Emitted when world connection is established.
		 */
		void connected();
		/**
		 * @brief Emitted when world connection is closed.
		 */
		void disconnected();
		/**
		 * @brief Emitted when a miniwindow output link is activated.
		 * @param actionType Link action type.
		 * @param action Link action payload.
		 */
		void miniWindowOutputActionActivated(int actionType, const QString &action);
		/**
		 * @brief Emitted when world window title changes.
		 */
		void windowTitleChanged();
		/**
		 * @brief Emitted when main window title changes.
		 */
		void mainTitleChanged();
		/**
		 * @brief Emitted when miniwindow presentation state changes.
		 * @param effects Presentation work required by the accepted mutations.
		 */
		void miniWindowsChanged(MiniWindowChangeEffects effects);
		/**
		 * @brief Emitted when watched script file changes.
		 */
		void scriptFileChangedDetected();
		/**
		 * @brief Emitted when world attribute changes.
		 * @param key Changed attribute key.
		 */
		void worldAttributeChanged(const QString &key);
		/**
		 * @brief Emitted after a plugin membership change has been committed.
		 */
		void pluginMembershipChanged();
		/**
		 * @brief Emitted when world Lua scripting becomes available or unavailable.
		 * @param available New world Lua scripting availability.
		 */
		void luaScriptingAvailabilityChanged(bool available);

	public:
		/**
		 * @brief Handles the queued raw-ingress drain event.
		 * @param event Event delivered by Qt.
		 * @return `true` when the event was handled.
		 */
		bool event(QEvent *event) override;

	private:
		/**
		 * @brief Publishes an exact incoming packet diagnostic.
		 * @param caption Direction label.
		 * @param packet Original bytes.
		 * @param number Packet number.
		 * @param operationId Optional ingress cancellation identity.
		 * @return Whether processing remains valid.
		 */
		bool publishIncomingPacketDebug(const QString &caption, const QByteArray &packet, qint64 number,
		                                quint64 operationId);
		/**
		 * @brief Accounts for automatic transport output independently of the active command or input.
		 * @param write Accepted protocol bytes and their write timestamp.
		 */
		void recordOutgoingProtocolWrite(const WorldSocketProtocolWrite &write);
		/**
		 * @brief Accounts for accepted writes and queues existing packet diagnostics.
		 * @param payload Accepted packet.
		 * @param written Accepted byte count.
		 * @param commandTransaction Optional command transaction.
		 * @param timestamp Transport acceptance time, or invalid to use the current time.
		 */
		void recordOutgoingWorldPacket(const QByteArray &payload, qint64 written,
		                               const QSharedPointer<OutboundCommandTransaction> &commandTransaction,
		                               const QDateTime                                  &timestamp = {});

		enum class RuntimeLocationKind : quint8;
		struct RuntimeLocationSlot;
		struct CausalOutboundScopeHandle
		{
				quint64            epoch{0};
				qsizetype          slot{-1};
				quint64            generation{0};

				[[nodiscard]] bool hasSlot() const noexcept
				{
					return epoch != 0 && slot >= 0 && generation != 0;
				}
		};
		enum class CausalOutboundStageResult : quint8
		{
			Immediate,
			Staged,
			Cancelled
		};
		struct CausalOutboundScopeSlot
		{
				QSharedPointer<CausalOutboundGroup> group;
				quint64                             generation{0};
				bool                                active{false};
		};
		/**
		 * @brief Applies one option-table binding without reloading unrelated settings.
		 * @param binding Exact runtime cache binding.
		 * @param value Stored numeric option value.
		 */
		void applyNumericWorldOption(WorldNumericOptionBinding binding, long long value);
		/**
		 * @brief Stores one world attribute with selectable generic runtime propagation.
		 * @param key Attribute name.
		 * @param value Attribute value.
		 * @param applyGenericEffects Apply normal attribute-driven cache refreshes when `true`.
		 */
		void setWorldAttributeImpl(const QString &key, const QString &value, bool applyGenericEffects);
		/**
		 * @brief Internal unpublished collection access for the two production mutation dispatchers and the test seam.
		 *
		 * These references are intentionally private: ordinary callers cannot mutate authoritative collections while
		 * bypassing persistence, generations, structure serials, or callback-snapshot publication. The command
		 * processor and Lua mutation accessor must publish through the matching committed mutation API before another
		 * callback boundary. Tests use the single `WorldRuntimeTestAccess` friend instead of widening this API.
		 */
		QList<Trigger>       &triggersMutable();
		QList<Alias>         &aliasesMutable();
		QList<Timer>         &timersMutable();
		QList<Plugin>        &pluginsMutable();
		[[nodiscard]] Plugin *pluginForIdMutable(const QString &pluginId);
		[[nodiscard]] Plugin *pluginForRuntimeLocation(quint64 runtimeLocationHandle,
		                                               quint64 runtimeInstanceId, int indexHint = -1,
		                                               int *resolvedIndex = nullptr);
		void                  synchronizeAliasRuntimeLocations(Plugin *plugin, int firstChangedIndex = 0);
		void                  synchronizeTriggerRuntimeLocations(Plugin *plugin, int firstChangedIndex = 0);
		void                  synchronizeTimerRuntimeLocations(Plugin *plugin, int firstChangedIndex = 0);
		void                  synchronizePluginRuntimeLocations(int firstChangedIndex = 0);
		void                  invalidateRuntimeLocation(quint64 runtimeLocationHandle);
		void                  invalidatePluginRuntimeLocations(Plugin &plugin);
		[[nodiscard]] quint64 allocateRuntimeLocation(RuntimeLocationKind kind, quint64 runtimeId,
		                                              quint64 ownerPluginLocationHandle, int index);
		[[nodiscard]] RuntimeLocationSlot  *runtimeLocationSlot(quint64             runtimeLocationHandle,
		                                                        RuntimeLocationKind expectedKind);
		/**
		 * @brief Internal mutable miniwindow access for WorldView, runtime implementation, and the test seam.
		 *
		 * Miniwindow pointers stay private so general callers cannot mutate callback-visible presentation state without
		 * going through WorldRuntime's window APIs and their snapshot publication. WorldView is a friend because it owns
		 * direct pointer-based hit testing and rendering, not authoritative collection mutation policy.
		 */
		[[nodiscard]] MiniWindow           *miniWindowMutable(const QString &name);
		[[nodiscard]] QVector<MiniWindow *> sortedMiniWindowsMutable();
		/**
		 * @brief Non-window inputs that change miniwindow layout results.
		 */
		struct MiniWindowLayoutPolicy
		{
				bool               forceUnscaledAbsolute{false};
				bool               dragCaptureActive{false};

				/**
				 * @brief Compares every captured miniwindow layout policy input.
				 * @param other Policy to compare.
				 * @return `true` when both policies have identical inputs.
				 */
				[[nodiscard]] bool operator==(const MiniWindowLayoutPolicy &other) const = default;
		};
		/**
		 * @brief Complete identity of one synchronized miniwindow layout result.
		 */
		struct MiniWindowLayoutCacheKey
		{
				quint64                mutationRevision{0};
				QSize                  clientSize;
				QSize                  ownerSize;
				MiniWindowLayoutPolicy policy;

				/**
				 * @brief Compares every authoritative miniwindow layout input.
				 * @param other Cache key to compare.
				 * @return `true` when both keys describe the same layout.
				 */
				[[nodiscard]] bool     operator==(const MiniWindowLayoutCacheKey &other) const = default;
		};
		/**
		 * @brief Returns the current non-window inputs to miniwindow layout.
		 * @return Current scaling and drag-capture policy.
		 */
		[[nodiscard]] MiniWindowLayoutPolicy currentMiniWindowLayoutPolicy() const;
		/**
		 * @brief Synchronizes both miniwindow layers when an authoritative layout input changed.
		 * @param clientSize Current output client size.
		 * @param ownerSize Owning widget size.
		 */
		void                  synchronizeMiniWindowLayout(const QSize &clientSize, const QSize &ownerSize);
		/**
		 * @brief Synchronizes both miniwindow layers against the attached primary view when available.
		 */
		void                  synchronizeMiniWindowLayoutForCurrentView();
		/**
		 * @brief Returns the revision of the last synchronized miniwindow presentation layout.
		 * @return Monotonic nonzero presentation-layout revision after the first synchronization.
		 */
		[[nodiscard]] quint64 miniWindowLayoutPresentationRevision() const noexcept;
		/**
		 * @brief Reads geometry constraints from the already-synchronized authoritative layout.
		 * @return Cached client dimensions and matching over/under absolute scales.
		 */
		[[nodiscard]] MiniWindowGeometryConstraintSnapshot
		     currentMiniWindowGeometryConstraintSnapshot() const;
		/**
		 * @brief Lays out one miniwindow presentation layer.
		 * @param clientSize Current output client size.
		 * @param ownerSize Owning widget size.
		 * @param underneath Layout behind output surface when `true`.
		 * @param policy Captured non-window layout inputs shared by both layer passes.
		 * @param orderedWindows Pre-sorted miniwindow list reused by both layer passes.
		 */
		void layoutMiniWindowLayer(const QSize &clientSize, const QSize &ownerSize, bool underneath,
		                           const MiniWindowLayoutPolicy &policy,
		                           const QVector<MiniWindow *>  &orderedWindows);
		/**
		 * @brief Publishes final presentation rows after both miniwindow layers are synchronized.
		 * @param orderedWindows Miniwindows whose final presentation state is published.
		 */
		void publishMiniWindowPresentations(const QVector<MiniWindow *> &orderedWindows);
		/**
		 * @brief Advances authoritative layout identity for an accepted layout-affecting mutation.
		 * @param effects Accepted mutation's presentation effects.
		 */
		void advanceMiniWindowLayoutMutationRevision(MiniWindowChangeEffects effects);

		struct LuaCallbackOutputCursorKey
		{
				quint64       outputStreamId{0};
				qint64        anchorLineNumber{0};

				bool          operator==(const LuaCallbackOutputCursorKey &) const = default;
				friend size_t qHash(const LuaCallbackOutputCursorKey &key, const size_t seed = 0) noexcept
				{
					return qHashMulti(seed, key.outputStreamId, key.anchorLineNumber);
				}
		};
		struct LuaCallbackOutputInsertionCursor
		{
				qint64                                        cursorLineNumber{0};
				qint64                                        anchorPosition{-1};
				qint64                                        cursorPosition{-1};
				std::shared_ptr<LuaCallbackOutputAnchorState> trackedAnchorState;
		};
		struct LuaContextBufferPresentation;
		struct LuaCallbackOutputPosition
		{
				int anchorIndex{-1};
				int insertionIndex{-1};
		};
		struct OutputLogCommitContext
		{
				qint64                   pendingLineNumber{0};
				std::optional<LineEntry> pendingLine;
		};
		/**
		 * @brief Returns the visible unfinished logical output line before an insertion point.
		 * @param insertionIndex Zero-based output-buffer insertion index.
		 * @return Accumulated text, spans, and flags for the unfinished line.
		 */
		[[nodiscard]] LineEntry openOutputLogLineBeforeIndex(int insertionIndex) const;
		/**
		 * @brief Appends text and complete style coverage to a logical line prepared for logging.
		 * @param line Logical line receiving the text.
		 * @param text Text to append.
		 * @param spans Sequential style spans for @p text.
		 * @param flags Line flags used to resolve styling for uncovered text.
		 */
		void appendOutputLogText(LineEntry &line, const QString &text, const QVector<StyleSpan> &spans,
		                         int flags) const;
		/**
		 * @brief Captures the unfinished logical log line preceding an output insertion.
		 * @param insertionIndex Zero-based output-buffer insertion point.
		 * @return Commit context that remains valid if presentation trims its physical predecessor.
		 */
		[[nodiscard]] OutputLogCommitContext prepareOutputLogCommit(int insertionIndex) const;
		/**
		 * @brief Applies committed unwrapped logical segments to sparse runtime log-line state.
		 * @param context Pre-commit unfinished-line context.
		 * @param logicalSegments Unwrapped segments committed by the presentation mutation.
		 * @param flags Flags assigned to the committed output.
		 * @param finalPhysicalLineNumber Physical line retaining the final unfinished segment, or zero.
		 * @return Completed logical lines in presentation order.
		 */
		[[nodiscard]] QVector<LineEntry> commitOutputLogSegments(OutputLogCommitContext    context,
		                                                         const QVector<LineEntry> &logicalSegments,
		                                                         int flags, qint64 finalPhysicalLineNumber);
		/**
		 * @brief Writes committed completed output lines through the session line logger.
		 * @param lines Completed logical output lines.
		 */
		void                             logCompletedOutputLines(const QVector<LineEntry> &lines) const;
		/**
		 * @brief Parses ANSI text and commits it to ordinary or anchored output.
		 * @param text ANSI output text.
		 * @param note Emit as note output when `true`.
		 * @param finishLine Complete the final logical line when `true`.
		 * @param anchorLineNumber Absolute anchored line number, or zero for ordinary output.
		 * @param anchorBufferIndex One-based anchored buffer position.
		 * @param anchorRelativeOffset Zero-based output offset from the anchor.
		 * @param replaceAnchor Replace the hidden anchor entry when `true`.
		 * @param flags Captured anchored-output flags.
		 * @param outputStreamId Callback output stream identity.
		 * @param anchorState Shared anchor presentation state.
		 * @param resolvedAnchorBufferIndex Receives the current one-based anchor position.
		 * @param outputIdentity Stable source and result identities for deferred callback output.
		 * @return `true` when output was committed.
		 */
		bool outputAnsiTextInternal(const QString &text, bool note, bool finishLine, qint64 anchorLineNumber,
		                            int anchorBufferIndex, int anchorRelativeOffset, bool replaceAnchor,
		                            int flags, quint64 outputStreamId = 0,
		                            const std::shared_ptr<LuaCallbackOutputAnchorState> &anchorState = {},
		                            int                             *resolvedAnchorBufferIndex = nullptr,
		                            const LuaCallbackOutputIdentity &outputIdentity            = {});
		/**
		 * @brief Writes styled output with exact flags and optional callback bookmark transfer.
		 * @param text Output text.
		 * @param spans Style spans for @p text.
		 * @param flags Exact flags for committed output lines.
		 * @param newLine Complete the final logical line when `true`.
		 * @param outputIdentity Stable source and result identities for deferred callback output.
		 * @return `true` when the complete output mutation was committed.
		 */
		bool outputStyledTextInternal(const QString &text, const QVector<StyleSpan> &spans, int flags,
		                              bool newLine, const LuaCallbackOutputIdentity &outputIdentity);
		[[nodiscard]] QVector<StyleSpan> inputEchoStyleSpans(const QString &text) const;
		/**
		 * @brief Commits prepared callback-output segments at a resolved line anchor.
		 * @param anchorLineNumber Absolute identity of the anchor line.
		 * @param anchorRelativeOffset Relative callback-output position after the anchor.
		 * @param replaceAnchor Replace the hidden anchor when it is still eligible.
		 * @param position Resolved current anchor and insertion indexes.
		 * @param segments Wrapped physical output-buffer segments to commit.
		 * @param flags Flags assigned to every committed segment.
		 * @param outputStreamId Callback-output stream identity.
		 * @param screenDrawLines Completed logical lines delivered to screen-draw callbacks.
		 * @param logContext Pre-commit unfinished logical log-line context.
		 * @param logicalLogSegments Unwrapped logical segments committed with @p segments.
		 * @param anchorState Shared anchor presentation state, when one is tracked.
		 * @param resolvedAnchorBufferIndex Receives the current one-based anchor position.
		 * @param outputIdentity Stable source and result identities for deferred callback output.
		 * @return `true` when the complete mutation was committed.
		 */
		bool                             writeLuaCallbackOutputSegmentsAtLineAnchor(
		    qint64 anchorLineNumber, int anchorRelativeOffset, bool replaceAnchor,
		    const LuaCallbackOutputPosition &position, const QVector<LineEntry> &segments, int flags,
		    quint64 outputStreamId, const QStringList &screenDrawLines, OutputLogCommitContext logContext,
		    const QVector<LineEntry>                            &logicalLogSegments,
		    const std::shared_ptr<LuaCallbackOutputAnchorState> &anchorState, int *resolvedAnchorBufferIndex,
		    const LuaCallbackOutputIdentity &outputIdentity);
		/**
		 * @brief Marks callback output layout as divergent when committed playback differs from its overlay.
		 * @param identity Callback overlay identities and expected replacement outcome.
		 * @param complete Whether the complete output mutation was committed.
		 * @param physicalLineCount Number of physical output lines committed by the mutation.
		 * @param replacedAnchor Whether committed playback replaced its anchored line.
		 */
		static void reconcileLuaCallbackOutputLayout(const LuaCallbackOutputIdentity &identity, bool complete,
		                                             int physicalLineCount, bool replacedAnchor);
		/**
		 * @brief Resolves bookmark transfer against the canonical runtime layout during ordered playback.
		 * @param identity Callback overlay identities captured when the output mutation was queued.
		 * @return Adjusted playback identity after divergence, or no value when the captured identity remains valid.
		 */
		[[nodiscard]] std::optional<LuaCallbackOutputIdentity>
		            adjustedLuaCallbackOutputIdentity(const LuaCallbackOutputIdentity &identity) const;
		/**
		 * @brief Publishes the first committed runtime line for deferred callback output.
		 * @param identity Shared deferred identity, when the callback presentation created one.
		 * @param absoluteLineNumber Committed `LineEntry::lineNumber` value.
		 */
		static void publishLuaCallbackLineIdentity(const LuaCallbackDeferredLineIdentity &identity,
		                                           qint64                                 absoluteLineNumber);
		/**
		 * @brief Publishes the runtime's non-stored current line for deferred callback output.
		 * @param identity Shared deferred identity for the callback-visible current line.
		 */
		void publishLuaCallbackCurrentLineIdentity(const LuaCallbackDeferredLineIdentity &identity) const;
		/**
		 * @brief Moves a callback current-line bookmark to the first committed output segment.
		 * @param source Stable identity of the callback current line.
		 * @param targetAbsoluteLineNumber Absolute identity of the first committed output segment.
		 */
		void transferLuaCallbackLineBookmark(const LuaCallbackLineIdentity &source,
		                                     qint64                         targetAbsoluteLineNumber);
		/**
		 * @brief Resolves an anchored-output cursor's current one-based Lua buffer position.
		 * @return Current anchor position, or zero when the anchor is no longer present.
		 */
		[[nodiscard]] int luaCallbackOutputAnchorBufferIndex(quint64 outputStreamId,
		                                                     qint64  anchorLineNumber) const;
		[[nodiscard]] bool
		registerLuaCallbackOutputAnchor(quint64 outputStreamId, qint64 anchorLineNumber,
		                                int anchorBufferIndex,
		                                const std::shared_ptr<LuaCallbackOutputAnchorState> &anchorState);
		void
		invalidateLuaCallbackOutputAnchor(quint64 outputStreamId, qint64 anchorLineNumber,
		                                  const std::shared_ptr<LuaCallbackOutputAnchorState> &anchorState);
		void indexLuaCallbackOutputCursor(const LuaCallbackOutputCursorKey &key);
		void unindexLuaCallbackOutputCursor(const LuaCallbackOutputCursorKey &key);
		void refreshTrackedLuaCallbackOutputAnchor(const LuaCallbackOutputCursorKey       &key,
		                                           const LuaCallbackOutputInsertionCursor &cursor,
		                                           const LuaContextBufferPresentation     &presentation);
		void refreshTrackedLuaCallbackOutputAnchorsForLine(qint64 anchorLineNumber);
		void invalidateTrackedLuaCallbackOutputAnchors();
		[[nodiscard]] bool
		resolveLuaCallbackOutputPosition(qint64 anchorLineNumber, int anchorBufferIndex,
		                                 int anchorRelativeOffset, bool replaceAnchor, quint64 outputStreamId,
		                                 const std::shared_ptr<LuaCallbackOutputAnchorState> &anchorState,
		                                 LuaCallbackOutputPosition                           &position);
		void insertOutputLineRange(int insertionIndex, QVector<LineEntry> entries);
		/**
		 * @brief States what the runtime caller needs from a callback dispatch.
		 */
		enum class PluginCallbackCompletionPolicy : quint8
		{
			Queued,
			CompletionRequired,
			ResultRequired
		};
		/**
		 * @brief Appends one output entry while maintaining line-number topology metadata.
		 * @param entry Entry to append.
		 */
		void                  appendOutputLine(LineEntry entry);
		[[nodiscard]] int     openOutputPrefixColumnsBeforeIndex(int insertionIndex) const;
		[[nodiscard]] QString openOutputTextBeforeIndex(int insertionIndex) const;
		/**
		 * @brief Captures runtime counters using already-resolved Note colors.
		 * @param includeStrings When `true`, includes string-valued runtime metadata fields.
		 * @param noteColourFore Resolved Note foreground color.
		 * @param noteColourBack Resolved Note background color.
		 * @param includeExternalStrings Include values that require external state queries.
		 * @return Captured runtime counters snapshot.
		 */
		[[nodiscard]] RuntimeCountersSnapshot
		runtimeCountersSnapshotWithResolvedNoteColours(bool includeStrings, long noteColourFore,
		                                               long noteColourBack,
		                                               bool includeExternalStrings = true) const;
		/**
		 * @brief Finds transport-decoded input statistics belonging to the current ingress execution.
		 * @return Batch metadata, or null outside native network input processing.
		 */
		[[nodiscard]] const WorldSocketInputMetadata *activeTransportInputMetadata() const;
		[[nodiscard]] QDateTime                       cachedScriptFileModTime() const;
		void refreshScriptFileWatcher(bool notifyChange, bool forceChange = false);
		// Internal plugin-callback, chat, save-snapshot, and log-rotation helpers.
		/**
		 * @brief Runs plugin callbacks until one returns false.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param payload Callback payload text.
		 * @return `true` when all callbacks returned true.
		 */
		bool callPluginCallbacksStopOnFalse(LuaCallbackEvent callbackEvent, const QString &payload);
		/**
		 * @brief Dispatches one no-argument Lua callback to a specific engine.
		 * @param engine Target callback engine.
		 * @param functionName Callback function name.
		 * @param completionPolicy Caller completion requirement.
		 * @param defaultResult Default callback result fallback.
		 */
		void dispatchSingleEngineNoArgCallback(const QSharedPointer<LuaCallbackEngine> &engine,
		                                       const QString                           &functionName,
		                                       PluginCallbackCompletionPolicy           completionPolicy,
		                                       bool                                     defaultResult = true);
		/**
		 * @brief Dispatches one authoritative no-argument plugin event to a specific engine.
		 * @param engine Target callback engine.
		 * @param callbackEvent Plugin callback event identity.
		 * @param completionPolicy Caller completion requirement.
		 * @param defaultResult Default callback result fallback.
		 */
		void dispatchSingleEngineNoArgPluginCallback(const QSharedPointer<LuaCallbackEngine> &engine,
		                                             LuaCallbackEvent                         callbackEvent,
		                                             PluginCallbackCompletionPolicy completionPolicy,
		                                             bool                           defaultResult = true);
		/**
		 * @brief Dispatches a world-attribute no-argument callback if configured.
		 * @param attributeName World attribute containing callback function name.
		 * @param completionPolicy Caller completion requirement.
		 */
		void dispatchWorldNoArgCallbackByAttribute(const QString                 &attributeName,
		                                           PluginCallbackCompletionPolicy completionPolicy);
		/**
		 * @brief Enqueues a callback-lane active-state transition.
		 * @param active New script-visible active state.
		 */
		void enqueueActiveStateTransition(bool active);
		/**
		 * @brief Dispatches one structured executor batch command.
		 * @param request Structured batch request payload.
		 * @return Executor batch dispatch result.
		 */
		[[nodiscard]] LuaBatchDispatchResult dispatchLuaBatch(const LuaBatchDispatchRequest &request) const;
		/**
		 * @brief Dispatches one structured executor batch command without waiting for completion.
		 * @param request Structured batch request payload.
		 */
		void dispatchLuaBatchAsync(const LuaBatchDispatchRequest &request) const;
		/**
		 * @brief Initializes one or more Lua engines with observed callback metadata.
		 * @param initRequests Initialization requests for each target engine.
		 * @param completionBarrier Wait for completion when `true`.
		 */
		void dispatchInitializeLuaEnginesWithObservedCallbacks(
		    const QVector<LuaEngineObservedInitializationRequest> &initRequests,
		    bool                                                   completionBarrier) const;
		/**
		 * @brief Installs world Lua source before live callback dispatch can begin.
		 * @param script Lua script text.
		 */
		void initializeLuaScriptText(const QString &script);
		/**
		 * @brief Tears down one or more Lua engines through the executor backend.
		 * @param engines Engines to teardown.
		 * @param completionBarrier Wait for completion when `true`.
		 */
		void dispatchTeardownLuaEngines(const QVector<QSharedPointer<LuaCallbackEngine>> &engines,
		                                bool completionBarrier) const;
		/**
		 * @brief Stores a pending connect request until plugin install startup work finishes.
		 * @param host Target host.
		 * @param port Target port.
		 */
		void queueDeferredConnectAfterPluginInstall(const QString &host, quint16 port);
		/**
		 * @brief Executes any queued connect request once plugin install startup work has completed.
		 */
		void maybeRunDeferredConnectAfterPluginInstall();
		/**
		 * @brief Executes deferred world-connect callbacks once plugin install startup work has completed.
		 */
		void maybeRunDeferredWorldConnectHandlers();
		/**
		 * @brief Finalizes world-ready connection state after transport/TLS handshake.
		 */
		void finalizeSocketConnectedState();
		/**
		 * @brief Invalidates connection-bound work and resets session state after transport disconnection.
		 */
		void handleSocketDisconnected();
		/**
		 * @brief Starts START-TLS socket upgrade when requested by telnet negotiation.
		 * @return `true` when upgrade start succeeds.
		 */
		bool beginStartTlsUpgrade();
		/**
		 * @brief Starts one-shot START-TLS fallback timer.
		 */
		void startStartTlsFallbackTimer();
		/**
		 * @brief Cancels pending START-TLS fallback timer callbacks.
		 */
		void cancelStartTlsFallbackTimer();
		/**
		 * @brief Clears parser events retained while validating a reload socket reattachment.
		 */
		void clearReloadReattachDeferredStreamState();
		/**
		 * @brief Runs plugin callbacks with string payload.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param payload Callback payload text.
		 * @param completionPolicy Caller completion requirement.
		 */
		void callPluginCallbacks(LuaCallbackEvent callbackEvent, const QString &payload,
		                         PluginCallbackCompletionPolicy completionPolicy);
		/**
		 * @brief Runs plugin callbacks without arguments.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param completionPolicy Caller completion requirement.
		 */
		void callPluginCallbacksNoArgs(LuaCallbackEvent               callbackEvent,
		                               PluginCallbackCompletionPolicy completionPolicy);
		/**
		 * @brief Runs callbacks until one returns true.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param arg1 Numeric callback argument.
		 * @param arg2 String callback argument.
		 * @return `true` when any callback returned true.
		 */
		bool callPluginCallbacksStopOnTrue(LuaCallbackEvent callbackEvent, long arg1, const QString &arg2);
		/**
		 * @brief Runs callbacks until one returns true with string payload.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param payload Callback payload text.
		 * @return `true` when any callback returned true.
		 */
		bool callPluginCallbacksStopOnTrueWithString(LuaCallbackEvent callbackEvent, const QString &payload);
		/**
		 * @brief Applies plugin byte-transform callbacks in sequence.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param payload Byte payload transformed in place.
		 */
		void callPluginCallbacksTransformBytes(LuaCallbackEvent callbackEvent, QByteArray &payload);
		/**
		 * @brief Applies plugin string-transform callbacks in sequence.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param payload String payload transformed in place.
		 */
		void callPluginCallbacksTransformString(LuaCallbackEvent callbackEvent, QString &payload);
		/**
		 * @brief Synchronizes the Telnet NAWS enabled state from current world settings.
		 */
		void synchronizeTelnetNawsEnabledState();
		/**
		 * @brief Pushes current terminal size via NAWS.
		 */
		void updateTelnetWindowSizeForNaws();
		/**
		 * @brief Resets ANSI rendering state machine.
		 */
		void resetAnsiRenderState();
		/**
		 * @brief Clears the pending incoming line while preserving the active decoder and style state.
		 */
		void clearIncomingPartialLineState();
		/**
		 * @brief Resets MXP rendering state machine.
		 */
		void resetMxpRenderState();
		/** Publishes the current parser/render state as an immutable callback root. */
		/**
		 * @brief Clears non-visual ANSI action context (links/send/prompt metadata).
		 */
		void clearAnsiActionContext();
		enum class RawIngressSource : quint8
		{
			Network,
			Simulation,
			ReloadReplay
		};
		struct RawIngressPayload;
		struct PendingSimulatedRawIngress;
		struct RawDataProcessingTask;
		struct MxpCallbackAwaiter;
		struct MxpPayloadProcessingState;
		struct IncomingLinePresentationBatch;
		struct IncomingPresentationChunk;
		/**
		 * @brief Owns one admitted unit of stream or protocol work until terminal completion.
		 */
		struct IncomingPresentationWork
		{
				QPointer<WorldRuntime>                    runtime;
				QSharedPointer<IncomingPresentationChunk> chunk;
				/**
				 * @brief Settles the unit on its runtime thread after its last owner releases it.
				 */
				~IncomingPresentationWork();
		};
		/**
		 * @brief Admits work to the current chunk.
		 * @return Shared terminal owner, or empty outside incoming work.
		 */
		[[nodiscard]] QSharedPointer<IncomingPresentationWork> acquireIncomingPresentationWork();
		/**
		 * @brief Settles one admitted unit.
		 * @param chunk Chunk owning the terminal unit.
		 */
		void finishIncomingPresentationWork(const QSharedPointer<IncomingPresentationChunk> &chunk);
		/**
		 * @brief Records actual presentation demand before mutation batches combine chunk origins.
		 * @param outputRequested Whether output synchronization or semantic repaint was requested.
		 * @param miniWindowsRequested Whether graphics or miniwindow presentation was requested.
		 * @param drawRequested Whether a draw notification was accepted.
		 */
		void recordIncomingPresentationRequests(bool outputRequested, bool miniWindowsRequested,
		                                        bool drawRequested) const;

		/**
		 * @brief Creates the parser's chunk owner.
		 * @param identity Ingress identity.
		 * @return Parser admission owner.
		 */
		[[nodiscard]] QSharedPointer<IncomingPresentationWork>
		beginIncomingPresentationChunk(quint64 identity);
		/**
		 * @brief Selects callback origin without adopting unrelated notifications.
		 * @param event Callback identity.
		 * @param preserveOperation Whether the request explicitly joins required logical work.
		 * @return Scoped chunk association.
		 */
		[[nodiscard]] QWeakPointer<IncomingPresentationChunk>
		incomingPresentationOrigin(LuaCallbackEvent event, bool preserveOperation) const;

		struct PluginCallbackDispatchCommand;
		struct SuspendedPluginCallbackDispatch;
		struct PendingPluginCallbackResultContinuation;
		/**
		 * @brief Drains queued raw ingress until input processing suspends or the queue becomes empty.
		 */
		void               drainPendingRawIngressPayloads();
		/**
		 * @brief Queues raw-ingress draining after a canceled operation's caller context has unwound.
		 */
		void               schedulePendingRawIngressPayloadDrain();
		void               beginRawIngressExecution(quint64 operationId);
		void               endRawIngressExecution(quint64 operationId);
		[[nodiscard]] bool rawIngressCancellationRequested(quint64 operationId) const;
		void               finalizeRawIngressCancellation(quint64 operationId);
		void               registerRawIngressContinuationTicket(quint64 operationId, quint64 ticket);
		/**
		 * @brief Queues incoming bytes together with their transport statistics.
		 * @param data Incoming bytes.
		 * @param source Input origin.
		 * @param metadata Statistics captured for these bytes.
		 */
		void               enqueueRawIngress(const QByteArray &data, RawIngressSource source,
		                                     const WorldSocketInputMetadata &metadata = {});
		/**
		 * @brief Starts one raw-ingress operation, suspending it when packet transformation is asynchronous.
		 * @param payload Raw ingress payload and retained mutation completion.
		 */
		void               processRawIngressPayload(RawIngressPayload payload);
		/**
		 * @brief Continues simulated ingress after OnPluginPacketReceived transforms its bytes.
		 * @param operationId Active raw-ingress operation identity.
		 * @param payload Transformed simulated input bytes.
		 */
		void               continueSimulatedRawIngress(quint64 operationId, const QByteArray &payload);
		/**
		 * @brief Completes the active raw-ingress operation and releases its retained mutation playback.
		 * @param operationId Active raw-ingress operation identity.
		 * @param payload Bytes to parse after packet transformation.
		 */
		void               finishRawIngressOperation(quint64 operationId, const QByteArray &payload);
		void               completeRawDataPayload(quint64 operationId);
		/**
		 * @brief Opens presentation batching for an incoming line that is starting execution.
		 * @return Owning lease closed after the line and its nested work finish, or empty during destruction.
		 */
		[[nodiscard]] QSharedPointer<IncomingLinePresentationBatch> acquireIncomingLinePresentationBatch();
		/**
		 * @brief Closes one completed active-line presentation lease.
		 */
		void                                                        finishIncomingLinePresentationBatch();
		/**
		 * @brief Parses one raw ingress payload within its active operation context.
		 * @param data Raw payload bytes to process.
		 * @param simulatedInput Whether the payload originated from simulation or replay.
		 * @param operationId Active raw-ingress operation identity, or zero for direct processing.
		 */
		void processRawDataPayloadInternal(const QByteArray &data, bool simulatedInput, quint64 operationId);
		[[nodiscard]] RawDataProcessingTask processMxpPayloadContinuable(MxpPayloadProcessingState state);
		[[nodiscard]] MxpCallbackAwaiter    awaitMxpCallback(LuaBatchDispatchRequest request);
		/**
		 * @brief Releases completed ingress operations from the causal stack, child before parent.
		 */
		void                                completeProcessedRawIngressOperations();
		/**
		 * @brief Cancels the exact active raw-ingress operation.
		 * @param operationId Active raw-ingress operation identity.
		 */
		void                                cancelRawIngressOperation(quint64 operationId);
		/**
		 * @brief Discards network/reload ingress belonging to an invalidated connection generation.
		 */
		void                                cancelStaleConnectionRawIngressOperations();
		[[nodiscard]] bool
		pluginCallbackCommandCancelled(const PluginCallbackDispatchCommand &command) const noexcept;
		[[nodiscard]] bool pluginCallbackResumePermittedDuringRuntimeDestruction(
		    const LuaBatchDispatchRequest &request) const noexcept;
		static void discardPluginCallbackMutations(LuaBatchDispatchResult &result);
		/**
		 * @brief Discards a canceled callback result and cancels any suspended Lua coroutine it owns.
		 * @param command Dispatch command that produced the result.
		 * @param result Canceled result to sanitize.
		 */
		void        discardCancelledPluginCallbackResult(const PluginCallbackDispatchCommand &command,
		                                                 LuaBatchDispatchResult              &result) const;
		void        queueSuspendedLuaCoroutineCancellation(const QSharedPointer<LuaCallbackEngine> &engine,
		                                                   quint64 engineModalResumeId) const;
		void        markSuspendedPluginCallbackResumeInFlight(quint64 runtimeResumeId);
		/**
		 * @brief Removes the connection-cancellation registration held by a suspended callback.
		 * @param suspended Suspended dispatch whose registration is removed.
		 */
		static void unregisterSuspendedPluginCallbackCancellation(SuspendedPluginCallbackDispatch &suspended);
		/**
		 * @brief Runs callbacks with numeric and string arguments.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param arg1 Numeric callback argument.
		 * @param arg2 String callback argument.
		 * @param completionPolicy Caller completion requirement.
		 */
		void        callPluginCallbacksWithNumberAndString(LuaCallbackEvent callbackEvent, long arg1,
		                                                   const QString                 &arg2,
		                                                   PluginCallbackCompletionPolicy completionPolicy);
		/**
		 * @brief Runs callbacks with byte payload.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param payload Byte payload.
		 * @param completionPolicy Caller completion requirement.
		 */
		void        callPluginCallbacksWithBytes(LuaCallbackEvent callbackEvent, const QByteArray &payload,
		                                         PluginCallbackCompletionPolicy completionPolicy);
		/**
		 * @brief Runs byte callbacks until one returns true.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param arg1 Numeric callback argument.
		 * @param payload Byte payload.
		 * @return `true` when any callback returned true.
		 */
		bool        callPluginCallbacksStopOnTrueBytes(LuaCallbackEvent callbackEvent, long arg1,
		                                               const QByteArray &payload);
		/**
		 * @brief Runs callbacks with numeric and byte arguments.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param arg1 Numeric callback argument.
		 * @param payload Byte payload.
		 * @param completionPolicy Caller completion requirement.
		 */
		void        callPluginCallbacksWithNumberAndBytes(LuaCallbackEvent callbackEvent, long arg1,
		                                                  const QByteArray              &payload,
		                                                  PluginCallbackCompletionPolicy completionPolicy);
		/**
		 * @brief Runs callbacks with two numbers and string.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param arg1 First numeric callback argument.
		 * @param arg2 Second numeric callback argument.
		 * @param arg3 String callback argument.
		 * @param completionPolicy Caller completion requirement.
		 * @param windowAddHotspotReentryBlocked Preserve WindowAddHotspot's add-induced callback guard.
		 */
		void callPluginCallbacksWithTwoNumbersAndString(LuaCallbackEvent callbackEvent, long arg1, long arg2,
		                                                const QString                 &arg3,
		                                                PluginCallbackCompletionPolicy completionPolicy,
		                                                bool windowAddHotspotReentryBlocked = false);
		/**
		 * @brief Runs callbacks until one returns false.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param arg1 Numeric callback argument.
		 * @param arg2 String callback argument.
		 * @return `true` when all callbacks returned true.
		 */
		bool callPluginCallbacksStopOnFalseWithNumberAndString(LuaCallbackEvent callbackEvent, long arg1,
		                                                       const QString &arg2);
		/**
		 * @brief Runs callbacks until one returns false.
		 * @param callbackEvent Authoritative callback event identity.
		 * @param arg1 First numeric callback argument.
		 * @param arg2 Second numeric callback argument.
		 * @param arg3 String callback argument.
		 * @return `true` when all callbacks returned true.
		 */
		bool callPluginCallbacksStopOnFalseWithTwoNumbersAndString(LuaCallbackEvent callbackEvent, long arg1,
		                                                           long arg2, const QString &arg3);
		/**
		 * @brief Returns whether any executable plugin exposes a callback function.
		 * @param functionName Callback function name.
		 * @return `true` when at least one plugin currently has the callback.
		 */
		bool hasAnyPluginCallback(const QString &functionName);
		/**
		 * @brief Clears callback-presence cache after plugin execution-state changes.
		 */
		void invalidatePluginCallbackPresenceCache();
		/**
		 * @brief Records callback-catalog snapshots for one plugin.
		 * @param pluginId Canonical plugin id from runtime-owned metadata; this internal sink does not normalize it.
		 * @param presentCallbacks Present callback-name set for that plugin.
		 * @param luaFunctions Full Lua function catalog for that plugin.
		 */
		void recordObservedPluginCallbackPresenceSnapshot(const QString       &pluginId,
		                                                  const QSet<QString> &presentCallbacks,
		                                                  const QSet<QString> &luaFunctions);
		/**
		 * @brief Schedules owner-thread publication of pending worker callback catalogs.
		 *
		 * Reports are coalesced, stable-state publication occurs only when catalog content changes, and the
		 * recipient cache is dirtied only when callback presence changes.
		 */
		void schedulePendingObservedPluginCallbackPresencePublication();
		/**
		 * @brief Describes authoritative callback-catalog changes found while draining worker reports.
		 */
		struct PluginCallbackCatalogChanges
		{
				bool               callbackPresence{false};
				bool               luaFunctions{false};

				/**
				 * @brief Returns whether either catalog changed.
				 * @return `true` when stable plugin snapshot publication is required.
				 */
				[[nodiscard]] bool any() const noexcept
				{
					return callbackPresence || luaFunctions;
				}
		};
		/**
		 * @brief Drains pending callback-catalog snapshots while the Plugins domain is already being populated.
		 * @return Independently classified callback-presence and Lua-function changes.
		 *
		 * Ordinary consumers must use publishPendingObservedPluginCallbackPresenceSnapshots() so draining cannot
		 * lose the stable-domain publication signal. This raw operation exists only to avoid recursively patching
		 * the Plugins domain from inside its own preparation step.
		 */
		[[nodiscard]] PluginCallbackCatalogChanges drainPendingObservedPluginCallbackPresenceSnapshots();
		/**
		 * @brief Drains worker callback catalogs and publishes the complete Plugins stable domain.
		 * @return `true` when authoritative catalog content changed.
		 */
		[[nodiscard]] bool                         publishPendingObservedPluginCallbackPresenceSnapshots();
		/**
		 * @brief Evaluates callback presence after the current Plugins preparation point without draining again.
		 * @param functionName Callback name.
		 * @return Whether an executable or warming plugin can receive the callback.
		 *
		 * Only Plugins-domain preparation uses this helper. A worker catalog arriving during conversion stays
		 * pending for the next callback boundary instead of recursively patching the domain being populated.
		 */
		[[nodiscard]] bool hasAnyPluginCallbackFromPreparedCatalog(const QString &functionName);
		/**
		 * @brief Drains worker catalogs and prepares callback-presence state before plugin snapshot conversion.
		 *
		 * This is the only side-effecting preparation step. The subsequent population helper is a pure read, so a
		 * worker catalog arriving during conversion remains pending for the next capture instead of being consumed
		 * after part of the snapshot has already been copied.
		 */
		void               prepareLuaCallbackPluginSnapshotState();
		[[nodiscard]] bool preparedPluginCallbackPresence(const QString &functionName) const;
		void               rebuildPluginCallbackPresenceCache();
		[[nodiscard]] bool isObservedPluginCallbackPropagationPending(const QString &functionName) const;
		[[nodiscard]] bool hasAnyExecutableLuaPluginRecipient() const;
		[[nodiscard]] QVector<int>
		     collectExecutablePluginRecipientIndicesWithWarmupFallback(const QString &functionName) const;
		void scheduleObservedPluginCallbackPropagation();
		void onObservedPluginCallbackPropagationCompleted(const QSet<QString> &propagatedCallbackNames);
		/**
		 * @brief Collects the fixed Lua recipient roster for a callback name.
		 * @param functionName Callback function name.
		 * @return Ordered callback-capable recipients, including currently disabled plugins.
		 */
		QVector<QSharedPointer<LuaCallbackEngine>>
		     collectPluginCallbackRecipients(const QString &functionName);
		/**
		 * @brief Captures the event-time executable view when a command owns a cached recipient roster.
		 * @param command Newly created callback command.
		 */
		void captureInitialPluginCallbackDispatchView(PluginCallbackDispatchCommand &command) const;
		/**
		 * @brief Builds the current executable view of a callback command's fixed recipient roster.
		 * @param command Callback command whose cached view may be refreshed.
		 * @param firstRecipientIndex First recipient position the executor may visit.
		 * @return Dispatch request retaining the original positional indexes.
		 */
		[[nodiscard]] LuaBatchDispatchRequest
		                          currentPluginCallbackDispatchRequest(PluginCallbackDispatchCommand &command,
								                                       int                            firstRecipientIndex = 0);
		/**
		 * @brief Checks whether plugin should receive async result callback for API name.
		 * @param plugin Plugin state entry.
		 * @param apiName API function name.
		 * @return `true` when callback should be dispatched.
		 */
		[[nodiscard]] static bool shouldDispatchPluginAsyncResult(const Plugin  &plugin,
		                                                          const QString &apiName);
		/**
		 * @brief Callback-command behavior flags; result retention requires synchronous executor dispatch.
		 */
		enum class PluginCallbackDispatchOption : quint8
		{
			None                  = 0,
			RetainResult          = 1 << 0,
			DispatchSynchronously = 1 << 1
		};
		Q_DECLARE_FLAGS(PluginCallbackDispatchOptions, PluginCallbackDispatchOption)
		struct PluginCallbackLaneCommand;
		struct PluginCallbackLaneQueue;
		struct PluginCallbackLaneQueueNode;
		struct PluginCallbackLaneQueueHandle;
		struct LuaEngineControlCommandState;
		/**
		 * @brief Enqueues one plugin callback command under an explicit completion contract.
		 * @param request Structured callback command payload.
		 * @param completionPolicy Whether the caller queues, waits for completion, or consumes the result.
		 * @return Callback command result payload.
		 */
		LuaBatchDispatchResult queuePluginCallbackDispatch(const LuaBatchDispatchRequest &request,
		                                                   PluginCallbackCompletionPolicy completionPolicy);
		/**
		 * @brief Captures callback-lane snapshot data used by bridge-forbidden Lua API reads.
		 * @param recipients Target plugin engines for this dispatch.
		 * @param lineSnapshotPolicy Output-line snapshot depth to attach.
		 * @return Snapshot payload for request-scoped callback caches.
		 */
		[[nodiscard]] QSharedPointer<const LuaCallbackSnapshot>
		captureLuaCallbackSnapshotForDispatch(const QVector<QSharedPointer<LuaCallbackEngine>> &recipients,
		                                      LuaCallbackLineSnapshotPolicy lineSnapshotPolicy =
		                                          LuaCallbackLineSnapshotPolicy::CountAndLast) const;
		/**
		 * @brief Captures mutable callback-lane snapshot data before handing it to one dispatch.
		 * @param recipients Target plugin engines for this dispatch.
		 * @param lineSnapshotPolicy Output-line snapshot depth to attach.
		 * @param reuseTurnChatSnapshot Reuse the turn-scoped chat snapshot within a coalesced partial-line turn.
		 * @return Mutable snapshot payload for request-scoped callback caches.
		 */
		[[nodiscard]] QSharedPointer<LuaCallbackSnapshot> captureLuaCallbackSnapshotForDispatchMutable(
		    const QVector<QSharedPointer<LuaCallbackEngine>> &recipients,
		    LuaCallbackLineSnapshotPolicy lineSnapshotPolicy    = LuaCallbackLineSnapshotPolicy::CountAndLast,
		    bool                          reuseTurnChatSnapshot = false) const;
		/**
		 * @brief Captures callback-lane snapshot data with a request-local action source override.
		 * @param recipients Target plugin engines for this dispatch.
		 * @param lineSnapshotPolicy Output-line snapshot depth to attach.
		 * @param actionSourceOverride Callback-local action source, or `-1` for no override.
		 * @return Snapshot payload for request-scoped callback caches.
		 */
		[[nodiscard]] QSharedPointer<const LuaCallbackSnapshot>
		captureLuaCallbackSnapshotForDispatchWithActionSource(
		    const QVector<QSharedPointer<LuaCallbackEngine>> &recipients,
		    LuaCallbackLineSnapshotPolicy lineSnapshotPolicy, int actionSourceOverride) const;
		/**
		 * @brief Captures snapshot data using every snapshot-related field carried by a request.
		 * @param request Callback request whose recipients, line policy, and action source must agree.
		 * @return Coherent request-scoped snapshot payload.
		 */
		[[nodiscard]] QSharedPointer<const LuaCallbackSnapshot>
		     captureLuaCallbackSnapshotForRequest(const LuaBatchDispatchRequest &request) const;
		/**
		 * @brief Promotes a callback's output anchor into the positional cursor registry.
		 * @param command Callback command that will outlive its capture point.
		 * @return `true` when the command has no anchor or its anchor was promoted successfully.
		 */
		bool promotePluginCallbackOutputAnchor(PluginCallbackDispatchCommand &command);
		/**
		 * @brief Releases a command-owned promoted output anchor.
		 * @param command Completed or abandoned callback command.
		 */
		void releasePluginCallbackOutputAnchor(PluginCallbackDispatchCommand &command);
		void applyCausalPluginCallbackSnapshotDeltas(PluginCallbackDispatchCommand &command) const;
		[[nodiscard]] QSharedPointer<LuaCallbackSnapshot> captureLuaCallbackStableSnapshotBase() const;
		/**
		 * @brief Applies request-local action source data to a mutable callback snapshot.
		 * @param snapshot Snapshot to stamp.
		 * @param actionSourceOverride Callback-local action source, or `-1` for no override.
		 */
		static void stampLuaCallbackSnapshotActionSource(LuaCallbackSnapshot &snapshot,
		                                                 int                  actionSourceOverride);
		/**
		 * @brief Exhaustive patch registry for stable callback-snapshot state.
		 *
		 * Adding a stable mutable field is not complete merely by adding it to the snapshot struct.
		 * Assign it to one of these domains (or add a new registry entry) and populate it through the same helper
		 * used by cold base construction. The registry's second value declares whether plugin load/unload must
		 * repopulate the domain; this mechanically expands a Plugins patch and replaces a second hand-maintained
		 * fanout list. Its third value declares domains whose population also updates derived plugin-info values,
		 * so causal revisions include that coupled Plugins state.
		 * populateLuaCallbackStableSnapshotDomains() is the sole domain-to-population registry: cold builds
		 * pass the complete mask derived from `Count`, while immediate and batched patches pass masks derived
		 * from their enum values. Handle a new domain in that method's switch and patch it at every
		 * authoritative mutation source. Plugin-indexed and item-scoped state uses the typed scope carried
		 * by the same patch path and generic pending store; do not create a parallel enum, encoded composite
		 * key, pending list, or build counter. Lua-originated writes additionally need their deferred
		 * journal/overlay path.
		 * See LuaCallbackSnapshot's extension contract for the required visibility tests.
		 */
		using LuaCallbackStableSnapshotDomain = ::LuaCallbackStableSnapshotDomain;
		/**
		 * @brief Optional narrowing for one stable-domain patch.
		 *
		 * An empty `pluginId` identifies world scope. `kind` explicitly selects owner, named-item, or member scope,
		 * so empty item and member names remain valid identifiers. `topologyMayChange`
		 * limits ordered name-list maintenance to operations that can create or remove the named item.
		 * `runtimeId` identifies an array independently of its mutable contents. Typed fields keep batching and
		 * population free of composite-key parsing conventions.
		 */
		struct LuaCallbackStableSnapshotPatchScope
		{
				QString                              pluginId;
				QString                              itemName;
				quint64                              runtimeId{0};
				LuaCallbackMiniWindowSnapshotChanges miniWindowChanges{
				    luaCallbackAllMiniWindowSnapshotChanges()};
				QString                            memberName;
				bool                               topologyMayChange{false};
				LuaCallbackStableSnapshotPatchKind kind{LuaCallbackStableSnapshotPatchKind::Owner};

				[[nodiscard]] static LuaCallbackStableSnapshotPatchScope owner(QString pluginId = {})
				{
					LuaCallbackStableSnapshotPatchScope result;
					result.pluginId = std::move(pluginId);
					result.kind     = LuaCallbackStableSnapshotPatchKind::Owner;
					return result;
				}
				[[nodiscard]] static LuaCallbackStableSnapshotPatchScope item(QString pluginId,
				                                                              QString itemName)
				{
					LuaCallbackStableSnapshotPatchScope result;
					result.pluginId = std::move(pluginId);
					result.itemName = std::move(itemName);
					result.kind     = LuaCallbackStableSnapshotPatchKind::Item;
					return result;
				}
				[[nodiscard]] static LuaCallbackStableSnapshotPatchScope
				member(QString pluginId, QString itemName, QString memberName)
				{
					LuaCallbackStableSnapshotPatchScope result;
					result.pluginId   = std::move(pluginId);
					result.itemName   = std::move(itemName);
					result.memberName = std::move(memberName);
					result.kind       = LuaCallbackStableSnapshotPatchKind::Member;
					return result;
				}
				bool operator==(const LuaCallbackStableSnapshotPatchScope &other) const
				{
					return pluginId == other.pluginId && itemName == other.itemName &&
					       memberName == other.memberName && runtimeId == other.runtimeId &&
					       topologyMayChange == other.topologyMayChange && kind == other.kind;
				}

				friend size_t qHash(const LuaCallbackStableSnapshotPatchScope &scope,
				                    const size_t                               seed = 0) noexcept
				{
					return qHashMulti(seed, scope.pluginId, scope.itemName, scope.memberName, scope.runtimeId,
					                  scope.topologyMayChange, scope.kind);
				}
		};
		struct PendingLuaCallbackArraySnapshotPatch
		{
				std::optional<LuaCallbackStableSnapshotPatchScope> itemScope;
				QHash<quint64, QSet<QString>>                      memberNamesByRuntimeId;
		};
		struct LuaCallbackArrayStablePatch
		{
				enum class Kind : quint8
				{
					None,
					Item,
					Member,
					Members
				};

				Kind                                             kind{Kind::None};
				bool                                             topologyMayChange{false};
				QString                                          memberName;
				QSet<QString>                                    memberNames;

				[[nodiscard]] static LuaCallbackArrayStablePatch item(bool topologyMayChange)
				{
					LuaCallbackArrayStablePatch result;
					result.kind              = Kind::Item;
					result.topologyMayChange = topologyMayChange;
					return result;
				}
				[[nodiscard]] static LuaCallbackArrayStablePatch member(QString memberName)
				{
					LuaCallbackArrayStablePatch result;
					result.kind       = Kind::Member;
					result.memberName = std::move(memberName);
					return result;
				}
				[[nodiscard]] static LuaCallbackArrayStablePatch members(QSet<QString> memberNames)
				{
					LuaCallbackArrayStablePatch result;
					result.kind        = Kind::Members;
					result.memberNames = std::move(memberNames);
					return result;
				}
		};
		class LuaCallbackArrayMemberPatchView
		{
			public:
				explicit LuaCallbackArrayMemberPatchView(const QString &memberName)
				    : m_memberName(&memberName)
				{
				}
				explicit LuaCallbackArrayMemberPatchView(const QSet<QString> &memberNames)
				    : m_memberNames(&memberNames)
				{
				}

				[[nodiscard]] bool isEmpty() const
				{
					return m_memberNames && m_memberNames->isEmpty();
				}
				[[nodiscard]] qsizetype size() const
				{
					return m_memberName ? 1 : m_memberNames->size();
				}
				void mergeInto(QSet<QString> &target) const
				{
					if (m_memberName)
						target.insert(*m_memberName);
					else
						target.unite(*m_memberNames);
				}
				template <typename Visitor> void forEach(Visitor visitor) const
				{
					if (m_memberName)
					{
						visitor(*m_memberName);
						return;
					}
					for (const QString &memberName : *m_memberNames)
						visitor(memberName);
				}

			private:
				const QString       *m_memberName{nullptr};
				const QSet<QString> *m_memberNames{nullptr};
		};
		struct PendingLuaCallbackStableSnapshotPatches
		{
				QSet<LuaCallbackStableSnapshotPatchScope>            scopes;
				QHash<QString, PendingLuaCallbackArraySnapshotPatch> arrayPatchesByName;
				LuaCallbackTargetedRulePatches                       targetedRulePatches;
		};
		[[nodiscard]] static constexpr quint32
		luaCallbackStableSnapshotDomainBit(const LuaCallbackStableSnapshotDomain domain)
		{
			return ::luaCallbackStableSnapshotDomainBit(domain);
		}
		[[nodiscard]] static constexpr quint32 luaCallbackAllStableSnapshotDomainsMask()
		{
			return ::luaCallbackAllStableSnapshotDomainsMask();
		}
		[[nodiscard]] static constexpr quint32 luaCallbackPluginIndexedStableSnapshotDomainsMask()
		{
			return ::luaCallbackPluginIndexedStableSnapshotDomainsMask();
		}
		[[nodiscard]] static constexpr quint32
		luaCallbackExpandedStableSnapshotDomainMask(const quint32 domainMask)
		{
			return (domainMask &
			        luaCallbackStableSnapshotDomainBit(LuaCallbackStableSnapshotDomain::Plugins)) != 0U
			           ? domainMask | luaCallbackPluginIndexedStableSnapshotDomainsMask()
					   : domainMask;
		}
		/**
		 * @brief Invalidates the cached stable callback-dispatch snapshot.
		 */
		void invalidateLuaCallbackDispatchSnapshot() const;
		/**
		 * @brief Applies and clears stable-domain patches coalesced by a mutation batch.
		 */
		/**
		 * @brief Applies queued stable snapshot patches to the cached base.
		 * @param publishTargetedRulePatches Publish compact rule-state patches when `true`; otherwise retain them
		 * for the next snapshot boundary.
		 */
		void applyPendingLuaCallbackSnapshotPatches(bool publishTargetedRulePatches) const;
		/**
		 * @brief Records one authoritative custom-entity change for immutable callback snapshots.
		 */
		void recordLuaCallbackEntityChange(const QByteArray &name, const QByteArray &value, bool present);
		/**
		 * @brief Records one custom-element change, or rebuilds the domain after a complete replacement.
		 */
		void recordLuaCallbackCustomElementChange(const QByteArray &name);
		/**
		 * @brief Clears callback entity slot state at a protocol reset boundary.
		 */
		void clearLuaCallbackEntityState();
		/**
		 * @brief Applies one deferred callback entity write when its captured identity still matches.
		 * @param name Normalized entity name.
		 * @param value New entity value.
		 * @param capturedSlot Entity slot observed by the callback, or zero when absent.
		 */
		void applyLuaCallbackEntityValue(const QString &name, const QString &value, quint32 capturedSlot);
		/**
		 * @brief Publishes pending custom-entity slot and name-index updates.
		 */
		void publishPendingLuaCallbackEntityChanges() const;
		/**
		 * @brief Queues or applies an owner-thread patch for one stable snapshot domain.
		 */
		void patchLuaCallbackStableSnapshot(LuaCallbackStableSnapshotDomain domain) const;
		/**
		 * @brief Queues or applies a plugin-scoped patch through the stable-domain registry.
		 * @param domain Stable domain supporting plugin scoping.
		 * @param pluginId Empty for world scope; otherwise the owning plugin id.
		 */
		void patchLuaCallbackStableSnapshot(LuaCallbackStableSnapshotDomain domain,
		                                    const QString                  &pluginId) const;
		/**
		 * @brief Queues or applies a plugin-and-item-scoped patch through the stable-domain registry.
		 */
		void patchLuaCallbackStableSnapshot(LuaCallbackStableSnapshotDomain domain, const QString &pluginId,
		                                    const QString &itemName) const;
		void patchLuaCallbackStableSnapshot(LuaCallbackStableSnapshotDomain            domain,
		                                    const LuaCallbackStableSnapshotPatchScope &scope) const;
		void patchLuaCallbackArraySnapshot(const QString &name, quint64 runtimeId,
		                                   bool topologyMayChange) const;
		void patchLuaCallbackArrayMemberSnapshots(const QString &name, quint64 runtimeId,
		                                          LuaCallbackArrayMemberPatchView memberNames) const;
		void patchLuaCallbackDatabaseSnapshot(const QString &name, bool topologyMayChange = false) const;
		/**
		 * @brief Publishes one causal array mutation and patches its stable snapshot scope.
		 * @param mutation Array mutation recorded for causal consumers.
		 * @param stablePatch Stable snapshot patch required by the mutation.
		 */
		void publishLuaCallbackArrayMutation(const LuaCallbackArrayMutation    &mutation,
		                                     const LuaCallbackArrayStablePatch &stablePatch) const;
		void applyDeferredLuaCallbackArrayMutation(const LuaCallbackArrayMutation &mutation);
		void queueLuaCallbackStableSnapshotPatch(LuaCallbackStableSnapshotDomain            domain,
		                                         const LuaCallbackStableSnapshotPatchScope &scope) const;
		/**
		 * @brief Removes pending and causal targeted rule patches superseded by a broader patch.
		 * @param domain Explicit stable snapshot domain whose expanded dependencies are rebuilt.
		 * @param pluginId Owner being rebuilt, or no value for a full-domain rebuild.
		 */
		void supersedeLuaCallbackTargetedRulePatches(LuaCallbackStableSnapshotDomain domain,
		                                             const std::optional<QString>   &pluginId) const;
		/**
		 * @brief Refreshes one full or scoped stable snapshot domain from authoritative runtime state.
		 */
		void applyLuaCallbackStableSnapshotPatch(
		    LuaCallbackStableSnapshotDomain                           domain,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope) const;
		void applyLuaCallbackArrayMemberSnapshotPatches(
		    const QString &name, const QHash<quint64, QSet<QString>> &memberNamesByRuntimeId) const;
		void applyLuaCallbackArrayMemberSnapshotPatches(const QString &name, quint64 runtimeId,
		                                                LuaCallbackArrayMemberPatchView memberNames) const;
		template <typename Range>
		void publishTargetedLuaCallbackRuleSnapshotPatches(LuaCallbackStableSnapshotDomain domain,
		                                                   const Range                    &patches) const;
		/**
		 * @brief Coalesces one exact rule runtime-state patch in the current mutation batch.
		 * @param domain Trigger, alias, or timer snapshot domain.
		 * @param patch Generation-checked rule patch.
		 */
		void queueLuaCallbackTargetedRuleSnapshotPatch(LuaCallbackStableSnapshotDomain     domain,
		                                               const LuaCallbackTargetedRulePatch &patch) const;
		/**
		 * @brief Publishes runtime-state changes for specific rules without rebuilding their owner list.
		 * @param domain Rule snapshot domain.
		 * @param pluginId Empty for world rules; otherwise the owning plugin id.
		 * @param changes Generation-checked rules and their independently changed snapshot portions.
		 */
		void markRuleRuntimeStatesChanged(LuaCallbackStableSnapshotDomain domain, const QString &pluginId,
		                                  const QVector<LuaCallbackRuleSnapshotChange> &changes) const;
		/**
		 * @brief Applies a stable-domain bit mask to the cached base.
		 */
		void applyLuaCallbackStableSnapshotPatches(quint32 domainMask) const;
		/**
		 * @brief Populates stable domains into any target snapshot through the single authoritative registry.
		 */
		void populateLuaCallbackStableSnapshotDomains(
		    LuaCallbackSnapshot &snapshot, quint32 domainMask,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		/**
		 * @brief Returns a mutable shallow copy of the cached stable dispatch snapshot.
		 * @return Snapshot copy ready for dispatch-volatile fields, or null when the cache is stale.
		 */
		[[nodiscard]] QSharedPointer<LuaCallbackSnapshot> cloneLuaCallbackDispatchSnapshotBase() const;
		/**
		 * @brief Clears fields rebuilt for each callback dispatch.
		 * @param snapshot Snapshot whose dispatch-volatile fields should be reset.
		 */
		static void clearLuaCallbackDispatchVolatileSnapshot(LuaCallbackSnapshot &snapshot);
		void        populateLuaCallbackTriggerSnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		void populateLuaCallbackAliasSnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		void populateLuaCallbackTimerSnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		void populateLuaCallbackWorldVariableSnapshots(LuaCallbackSnapshot &snapshot) const;
		void populateLuaCallbackPluginVariableSnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		void populateLuaCallbackWorldAttributeSnapshots(LuaCallbackSnapshot &snapshot) const;
		void populateLuaCallbackArraySnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		void populateLuaCallbackColourSnapshots(LuaCallbackSnapshot &snapshot) const;
		void populateLuaCallbackCustomElementSnapshots(LuaCallbackSnapshot &snapshot) const;
		void populateLuaCallbackMapperSnapshots(LuaCallbackSnapshot &snapshot) const;
		void populateLuaCallbackDatabaseSnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		/**
		 * @brief Refreshes SQLite change counters stored with one database entry.
		 * @param entry Open database entry to query and update.
		 */
		static void refreshDatabaseChangeCounters(DatabaseEntry &entry);
		void        populateLuaCallbackMacroSnapshots(LuaCallbackSnapshot &snapshot) const;
		void        populateLuaCallbackKeypadSnapshots(LuaCallbackSnapshot &snapshot) const;
		void        populateLuaCallbackAcceleratorSnapshots(LuaCallbackSnapshot &snapshot) const;
		void        populateLuaCallbackPluginSnapshots(LuaCallbackSnapshot &snapshot) const;
		void        populateLuaCallbackMiniWindowSnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		/**
		 * @brief Rebuilds stable trigger wildcard state, optionally for one rule.
		 */
		void populateLuaCallbackTriggerWildcardSnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		/**
		 * @brief Rebuilds stable alias wildcard state, optionally for one rule.
		 */
		void populateLuaCallbackAliasWildcardSnapshots(
		    LuaCallbackSnapshot                                      &snapshot,
		    const std::optional<LuaCallbackStableSnapshotPatchScope> &scope = std::nullopt) const;
		/**
		 * @brief Rebuilds mutable chat-connection snapshot state.
		 * @param snapshot Snapshot to update.
		 */
		void populateLuaCallbackChatSnapshot(LuaCallbackSnapshot &snapshot) const;
		/**
		 * @brief Rebuilds mutable local and cross-world UDP snapshot state.
		 * @param snapshot Snapshot to update.
		 */
		void populateLuaCallbackUdpSnapshot(LuaCallbackSnapshot &snapshot) const;
		/**
		 * @brief Invalidates the application-wide UDP presentation after local listener ownership changes.
		 */
		void invalidateLuaCallbackUdpPresentationSnapshot() const;
		/**
		 * @brief Applies a plugin enabled-state transition and optionally marks its per-world state modified.
		 */
		bool setPluginEnabledState(const QString &pluginId, bool enable, bool markWorldModified);
		void finishPluginEnabledStateChange(const QString &pluginId, bool enable);
		struct PendingPluginUnload;
		bool startPluginUnload(const QString &pluginId, QString *error,
		                       std::function<void(bool)> completion = {});
		void continueUnloadPluginAfterClose(const QSharedPointer<PendingPluginUnload> &operation);
		void finishUnloadPluginRemoval(const QSharedPointer<PendingPluginUnload> &operation);
		void completePluginUnload(const QSharedPointer<PendingPluginUnload> &operation, bool success);
		/**
		 * @brief Normalizes rule identities and advances collection revisions after plugin replacement or reordering.
		 */
		void notePluginStructureMutation();
		/**
		 * @brief Marks a per-world plugin enabled-state change, including for automatically loaded global plugins.
		 */
		void markPluginEnabledStateChanged();
		/**
		 * @brief Marks a world-owned plugin include change; automatic global membership is not world-owned.
		 */
		void markLocalPluginIncludeChanged(bool global);
		/**
		 * @brief Rebuilds asynchronous sound-buffer snapshot state.
		 * @param snapshot Snapshot to update.
		 */
		void populateLuaCallbackSoundSnapshot(LuaCallbackSnapshot &snapshot) const;
		/**
		 * @brief Returns the immutable command/view presentation, rebuilding it only after owner invalidation.
		 * @return Shared presentation retained by issued callbacks.
		 */
		[[nodiscard]] QSharedPointer<const LuaCallbackCommandUiPresentationSnapshot>
		     luaCallbackCommandUiPresentationSnapshot() const;
		/**
		 * @brief Marks callback-visible command/view presentation dirty.
		 */
		void invalidateLuaCallbackCommandUiPresentationSnapshot() const;
		/**
		 * @brief Returns immutable sound-buffer presentation for a callback dispatch.
		 * @return Shared presentation retained by issued callbacks.
		 */
		[[nodiscard]] QSharedPointer<const LuaCallbackSoundPresentationSnapshot>
		     luaCallbackSoundPresentationSnapshot() const;
		/**
		 * @brief Marks callback-visible sound-buffer presentation dirty.
		 */
		void invalidateLuaCallbackSoundPresentationSnapshot() const;
		/**
		 * @brief Records a completed sound change in the active causal mutation segment.
		 * @param changes Immutable projection of the affected sound channels.
		 */
		void publishLuaCallbackSoundMutation(const LuaCallbackSoundPresentationSnapshot &changes);

		/**
		 * @brief Populates fields that must reflect the current callback dispatch.
		 * @param snapshot Snapshot to update.
		 * @param lineSnapshotPolicy Output-line snapshot depth to attach.
		 * @param reuseTurnChatSnapshot Reuse the turn-scoped chat domain for coalesced partial-line capture.
		 */
		void populateLuaCallbackDispatchVolatileSnapshot(LuaCallbackSnapshot          &snapshot,
		                                                 LuaCallbackLineSnapshotPolicy lineSnapshotPolicy,
		                                                 bool reuseTurnChatSnapshot) const;
		/**
		 * @brief Invalidates cached callback output-line snapshots.
		 */
		void invalidateLuaCallbackLineBufferSnapshot() const;
		/**
		 * @brief Marks only the non-stored current-line portion of callback snapshots stale.
		 */
		void invalidateLuaCallbackCurrentLineSnapshot() const;
		/**
		 * @brief Refreshes current-line fields while retaining cached materialized-line data.
		 * @param snapshot Cached line-buffer snapshot to refresh when stale.
		 */
		void refreshLuaCallbackCurrentLineSnapshot(
		    QSharedPointer<const LuaCallbackLineBufferSnapshot> &snapshot) const;
		/**
		 * @brief Removes a contiguous output-buffer range and reconciles all line-identity state.
		 * @param firstIndex Zero-based first line to remove.
		 * @param count Maximum number of lines to remove.
		 * @return Number of lines removed.
		 */
		int  removeOutputLineRange(int firstIndex, int count);
		/**
		 * @brief Reconciles the active incoming-line identity after replacing the complete buffer.
		 */
		void reconcileIncomingLineAfterOutputReplacement();
		/**
		 * @brief Populates the stable output anchor for a callback snapshot.
		 */
		void populateLuaCallbackOutputAnchorSnapshot(LuaCallbackSnapshot &snapshot) const;
		/**
		 * @brief Immutable mapping between physical output storage and Lua-visible buffer indexes.
		 */
		struct LuaContextBufferPresentation
		{
				int  physicalLineCount{0};            ///< Lines physically stored in the output buffer.
				int  deferredHiddenPhysicalIndex{-1}; ///< Stored line excluded from Lua presentation.
				bool hasPendingLine{false}; ///< Whether an unbuffered pending callback line follows storage.
				bool hasCurrentLine{false}; ///< Whether a non-stored current line follows materialized lines.

				/**
				 * @brief Returns the number of physically stored lines visible to Lua.
				 * @return Visible stored-line count.
				 */
				[[nodiscard]] int storedLineCount() const
				{
					return physicalLineCount - (deferredHiddenPhysicalIndex >= 0 ? 1 : 0);
				}
				/**
				 * @brief Returns the count backed by storage or a pending callback line.
				 * @return Materialized Lua-visible line count.
				 */
				[[nodiscard]] int materializedLineCount() const
				{
					return storedLineCount() + (hasPendingLine ? 1 : 0);
				}
				/**
				 * @brief Returns the complete Lua-visible line count, including the non-stored current line.
				 * @return Complete Lua-visible line count.
				 */
				[[nodiscard]] int lineCount() const
				{
					return materializedLineCount() + (hasCurrentLine ? 1 : 0);
				}
				/**
				 * @brief Maps a one-based Lua buffer index to stored logical indexing.
				 * @param bufferIndex One-based Lua buffer-presentation index.
				 * @return Zero-based stored logical index, or `-1` for a non-stored index.
				 */
				[[nodiscard]] int physicalIndexForBufferIndex(const int bufferIndex) const
				{
					const int storedIndex = bufferIndex - 1;
					if (storedIndex < 0 || storedIndex >= storedLineCount())
						return -1;
					return storedIndex +
					       (deferredHiddenPhysicalIndex >= 0 && storedIndex >= deferredHiddenPhysicalIndex
					            ? 1
								: 0);
				}
				/**
				 * @brief Maps stored logical indexing to a one-based Lua buffer index.
				 * @param physicalIndex Zero-based stored logical index.
				 * @return One-based Lua buffer-presentation index, or `0` when excluded or invalid.
				 */
				[[nodiscard]] int bufferIndexForPhysicalIndex(const int physicalIndex) const
				{
					if (physicalIndex < 0 || physicalIndex >= physicalLineCount ||
					    physicalIndex == deferredHiddenPhysicalIndex)
					{
						return 0;
					}
					return physicalIndex + 1 -
					       (deferredHiddenPhysicalIndex >= 0 && physicalIndex > deferredHiddenPhysicalIndex
					            ? 1
								: 0);
				}
		};
		/**
		 * @brief Captures the current Lua-visible output-buffer mapping once.
		 * @return Current physical-to-presentation mapping.
		 */
		[[nodiscard]] LuaContextBufferPresentation luaContextBufferPresentation() const;
		/**
		 * @brief Creates or removes the non-stored Lua current line.
		 * @param present Whether the current line must exist.
		 */
		void                                       setLuaCurrentLinePresent(bool present);
		/**
		 * @brief Creates the non-stored Lua current line for persisted partial input outside an active line context.
		 * @return `true` when the current line became visible.
		 */
		[[nodiscard]] bool                         ensureLuaCurrentLineForPersistedPartialInput();
		/**
		 * @brief Builds fresh metadata for the next Lua-visible current line.
		 * @return Current-line metadata with a valid identity and timing values.
		 */
		[[nodiscard]] LineEntry                    newLuaCurrentLineMetadata() const;
		/**
		 * @brief Builds the active output style for the Lua-visible current line.
		 * @return Zero-length style using the current ANSI/MXP state and resolved default colors.
		 */
		[[nodiscard]] StyleSpan                    luaCurrentLineStyleSpan() const;
		/**
		 * @brief Builds the metadata and active-style template used for a new Lua current line.
		 * @return Empty current-line template independent of current-line visibility.
		 */
		[[nodiscard]] LineEntry                    luaCurrentLineTemplate() const;
		/**
		 * @brief Reconciles the non-stored current line after materialized output reaches the tail.
		 * @param hardReturn Whether the new tail output ended with a hard return.
		 */
		void                                       reconcileLuaCurrentLineAfterTailOutput(bool hardReturn);
		/**
		 * @brief Advances the reserved current-line identity after non-tail callback output allocates lines.
		 */
		void                                       synchronizeLuaCurrentLineAbsoluteNumber();
		/**
		 * @brief Builds the Lua current-line entry from stable metadata and pending text.
		 * @return Current-line entry, or no value when there is no current line.
		 */
		[[nodiscard]] std::optional<LineEntry>     luaCurrentLineEntry() const;
		/**
		 * @brief Returns a stored line at a one-based Lua buffer-presentation index without copying it.
		 * @param bufferIndex One-based Lua buffer-presentation index.
		 * @param presentation Previously captured Lua-visible buffer mapping.
		 * @return Stored line pointer, or `nullptr` for an invalid index or an unbuffered pending line.
		 */
		[[nodiscard]] const LineEntry      *
		luaContextStoredLineEntryAtBufferIndex(int                                 bufferIndex,
		                                            const LuaContextBufferPresentation &presentation) const;
		/**
		 * @brief Resolves a callback matched line from its maintained or captured position.
		 * @param preferredBufferIndex One-based position captured with the stable line identity.
		 * @param absoluteLineNumber Stable absolute line identity to resolve.
		 * @param resolvedBufferIndex Output current one-based buffer-presentation index.
		 * @param entry Output copy of the selected line.
		 * @return `true` when the matched line remains in the Lua buffer presentation.
		 */
		bool resolveLuaCallbackMatchedLineEntry(int preferredBufferIndex, qint64 absoluteLineNumber,
		                                        int &resolvedBufferIndex, LineEntry &entry) const;
		void resetIncomingLineLuaContext();
		struct IncomingLineLuaContextState;
		[[nodiscard]] IncomingLineLuaContextState captureIncomingLineLuaContextState() const;
		/**
		 * @brief Restores a saved incoming context and reconciles positions changed by nested work.
		 * @param state Captured parent line context.
		 */
		void              restoreIncomingLineLuaContextState(const IncomingLineLuaContextState &state);
		void              removeDeferredHiddenIncomingLine();
		[[nodiscard]] int deferredHiddenIncomingLineIndex() const;
		/**
		 * @brief Notifies or defers a runtime output-line refresh.
		 * @param runtimeLineIndex Optional zero-based runtime line index that changed.
		 */
		void              notifyOutputViewLineChanged(int runtimeLineIndex = -1);
		/**
		 * @brief Notifies or defers presentation of newly appended runtime tail lines.
		 * @param removedHeadCount Exact number of physical output-buffer head entries evicted by append.
		 */
		void              notifyOutputViewLineAppended(int removedHeadCount = 0);
		/**
		 * @brief Notifies or defers presentation of multiple newly appended runtime tail lines.
		 * @param firstAppendedIndex Zero-based inclusive start of surviving appended lines.
		 * @param lastAppendedIndexExclusive Zero-based exclusive end of surviving appended lines.
		 * @param structuralEdit Physical-buffer edit before any reported head eviction.
		 * @param removedHeadCount Exact number of physical output-buffer head entries evicted by the mutation.
		 */
		void notifyOutputViewLinesAppended(int firstAppendedIndex, int lastAppendedIndexExclusive,
		                                   OutputBufferEdit structuralEdit, int removedHeadCount);
		/**
		 * @brief Assigns the next sequence and publishes one output presentation mutation.
		 * @param mutation Mutation to sequence and publish.
		 */
		void publishOutputPresentationMutation(OutputPresentationMutation &mutation) const;
		/**
		 * @brief Notifies or defers a tail mutation containing both changed and appended ranges.
		 * @param firstChangedIndex Zero-based inclusive start of surviving changed lines.
		 * @param lastChangedIndexExclusive Zero-based exclusive end of surviving changed lines.
		 * @param firstAppendedIndex Zero-based inclusive start of surviving appended lines.
		 * @param lastAppendedIndexExclusive Zero-based exclusive end of surviving appended lines.
		 * @param structuralEdit Physical-buffer edit before any reported head eviction.
		 * @param removedHeadCount Exact number of physical output-buffer head entries evicted by the mutation.
		 */
		void notifyOutputViewTailRangeChangedAndLinesAppended(
		    int firstChangedIndex, int lastChangedIndexExclusive, int firstAppendedIndex,
		    int lastAppendedIndexExclusive, OutputBufferEdit structuralEdit, int removedHeadCount);
		/**
		 * @brief Notifies or defers a runtime output range restitch.
		 * @param runtimeLineIndex Zero-based runtime line index where restitching starts.
		 * @param runtimeLineEndExclusive First runtime index known to be unchanged, or `-1` when unknown.
		 * @param structuralEdit Optional physical-buffer edit that produced the changed range.
		 * @param removedHeadCount Exact number of physical output-buffer head entries evicted by the mutation.
		 */
		void notifyOutputViewRangeChanged(int runtimeLineIndex, int runtimeLineEndExclusive,
		                                  OutputBufferEdit structuralEdit   = {-1, 0, 0},
		                                  int              removedHeadCount = 0);
		/**
		 * @brief Maps pending batched presentation coordinates through structural edits.
		 * @param structuralEdits Ordered physical-buffer edits to apply.
		 */
		void transformPendingOutputViewRanges(std::span<const OutputBufferEdit> structuralEdits);
		/**
		 * @brief Clears every pending runtime-output presentation notification.
		 */
		void resetPendingOutputViewMutationNotifications();
		/**
		 * @brief Rebuilds every attached presentation from the runtime output buffer.
		 */
		void rebuildOutputPresentationViews() const;
		/**
		 * @brief Clears presentation-local output state in every attached view.
		 */
		void clearOutputPresentationViews();
		/**
		 * @brief Flushes pending batched runtime output view refresh.
		 */
		void flushOutputViewMutationBatch();
		/**
		 * @brief Publishes pending output mutations required to resolve callback-visible selection coordinates.
		 */
		void synchronizeCallbackOutputSelectionPresentation();
		/**
		 * @brief Commits pending unterminated incoming output to runtime storage without presentation callbacks.
		 *
		 * @warning This is a storage-only primitive. Its sole production caller is the implementation of
		 * WorldView::commitPendingIncomingPartialOutput(). All other production code must use that presentation
		 * boundary so a successful commit clears the partial overlay before requesting the corresponding
		 * OnPluginScreendraw dispatch. WorldRuntimeTestAccess may call this primitive directly in tests that
		 * deliberately exercise storage without presentation.
		 *
		 * @param committedText Receives the unwrapped completed line text.
		 * @param committedLineNumber Receives the stable runtime line number of the committed line.
		 * @param committedPartialLineRevision Receives the stable identity of the committed partial line.
		 * @return `true` when a pending partial line was committed.
		 */
		bool commitPendingIncomingPartialLineStorage(QString *committedText,
		                                             qint64  *committedLineNumber          = nullptr,
		                                             quint64 *committedPartialLineRevision = nullptr);
		/**
		 * @brief Publishes a partial incoming line after presenting completed output first.
		 * @param line Partial line text to publish.
		 * @param spans Style spans for the partial line.
		 * @param partialLineRevision Stable identity of the partial line update.
		 * @param serverSideWrapActive Whether NAWS governed wrapping when this logical line began.
		 */
		void publishIncomingStyledLinePartial(const QString &line, const QVector<StyleSpan> &spans,
		                                      quint64 partialLineRevision, bool serverSideWrapActive);
		/**
		 * @brief Publishes the rendered partial-line presentation to every attached view.
		 * @param text Rendered partial line text.
		 * @param spans Rendered partial line styles.
		 * @param partialLineRevision Stable identity of the partial line update.
		 * @return `true` when the current partial-line presentation accepted the update.
		 */
		[[nodiscard]] bool publishPartialOutputPresentation(const QString            &text,
		                                                    const QVector<StyleSpan> &spans,
		                                                    quint64                   partialLineRevision);
		/**
		 * @brief Clears the shared partial-line presentation in every attached view.
		 */
		void               clearPartialOutputPresentation();
		/**
		 * @brief Clears the shared partial-line presentation when it has the expected identity.
		 * @param expectedPartialLineRevision Stable identity permitted to be cleared.
		 * @return `true` when matching presentation state was cleared.
		 */
		[[nodiscard]] bool clearPartialOutputPresentation(quint64 expectedPartialLineRevision);
		/**
		 * @brief Rebinds the shared partial presentation to a completed runtime line and clears it.
		 * @param partialLineRevision Stable identity of the completed partial line.
		 * @param runtimeLineNumber Stable completed runtime line number.
		 */
		void completePartialOutputPresentation(quint64 partialLineRevision, qint64 runtimeLineNumber);
		/**
		 * @brief Returns the current rendered partial-line text.
		 * @return Shared partial presentation text.
		 */
		[[nodiscard]] const QString            &partialOutputPresentationText() const noexcept;
		/**
		 * @brief Returns the current rendered partial-line styles.
		 * @return Shared partial presentation style spans.
		 */
		[[nodiscard]] const QVector<StyleSpan> &partialOutputPresentationSpans() const noexcept;
		/**
		 * @brief Returns the stable identity of the current rendered partial line.
		 * @return Partial-line revision associated with the presentation state.
		 */
		[[nodiscard]] quint64                   partialOutputPresentationRevision() const noexcept;
		/**
		 * @brief Returns whether an output presentation mutation batch is active.
		 * @return `true` while presentation changes are being batched.
		 */
		[[nodiscard]] bool                      outputPresentationMutationBatchActive() const noexcept;
		/**
		 * @brief Returns whether the active batch suppresses draw callback notifications.
		 * @return `true` when draw callback presentation is suppressed.
		 */
		[[nodiscard]] bool outputPresentationMutationBatchSuppressesDraw() const noexcept;
		/**
		 * @brief Advances the current partial-line identity and invalidates obsolete queued callbacks.
		 * @param revision New partial-line revision.
		 */
		void               setIncomingPartialLineRevision(quint64 revision);
		/**
		 * @brief Invalidates the queued callback for the previous partial-line identity.
		 */
		void               invalidatePendingPartialLineDispatch();
		/**
		 * @brief Captures or reuses immutable callback output-line snapshot data.
		 * @param lineSnapshotPolicy Output-line snapshot depth to attach.
		 * @return Shared line-buffer snapshot for line API dispatches.
		 */
		[[nodiscard]] QSharedPointer<const LuaCallbackLineBufferSnapshot>
		captureLuaCallbackLineBufferSnapshotForDispatch(
		    LuaCallbackLineSnapshotPolicy lineSnapshotPolicy) const;
		/**
		 * @brief Enqueues one plugin callback command for async completion.
		 * @param request Structured callback command payload.
		 * @param completion Optional callback receiving dispatch result after worker completion.
		 * @param preserveLogicalOperationContext Join the callback and its mutations to the current logical operation.
		 */
		void
		queuePluginCallbackDispatchAsync(const LuaBatchDispatchRequest                      &request,
		                                 std::function<void(const LuaBatchDispatchResult &)> completion = {},
		                                 bool preserveLogicalOperationContext = false);
		/**
		 * @brief Dispatches a result-dependent callback or suspends its owning runtime operation.
		 * @param request Structured callback command payload.
		 * @param continuationFactory Lazy caller-specific continuation factory.
		 * @return Inline result or the ticket for a suspended operation.
		 */
		LuaCallbackContinuationDispatchResult
		dispatchPluginCallbackWithContinuation(const LuaBatchDispatchRequest        &request,
		                                       LuaCallbackResultContinuationFactory &continuationFactory);
		/**
		 * @brief Dispatches a callback and invokes a completion when asynchronous work finishes.
		 * @param request Structured callback command payload.
		 * @param completion Completion receiving whether dispatch was canceled.
		 * @return `true` when dispatch completed inline.
		 */
		bool               dispatchPluginCallbackContinuable(const LuaBatchDispatchRequest &request,
		                                                     std::function<void(bool)>      completion);
		/**
		 * @brief Returns whether callback delivery must suspend the current runtime operation.
		 * @return `true` while callback completion or a deferred mutation is being delivered.
		 */
		[[nodiscard]] bool callbackDispatchRequiresContinuation() const noexcept;
		/**
		 * @brief Dispatches one world callback without blocking callback completion delivery.
		 * @param worldCallbackAttribute World option containing the callback function name.
		 * @param worldCallbackKind Dispatch signature used by the world callback.
		 * @param worldCallbackEvent Event identity associated with the world callback.
		 * @param completion Completion receiving whether callback delivery was canceled.
		 */
		void               dispatchWorldNoArgCallbackContinuable(const QString                   &worldCallbackAttribute,
		                                                         LuaBatchDispatchKind             worldCallbackKind,
		                                                         LuaCallbackEvent                 worldCallbackEvent,
		                                                         const std::function<void(bool)> &completion);
		/**
		 * @brief Dispatches ordered world and plugin lifecycle callbacks with world-action context.
		 * @param worldCallbackAttribute World option containing the callback function name.
		 * @param worldCallbackKind Dispatch signature used by the world callback.
		 * @param worldCallbackEvent Event identity associated with the world callback.
		 * @param pluginCallbackEvent Plugin event dispatched after the world callback.
		 * @param completion Completion invoked after the world-action context is restored.
		 */
		void dispatchWorldActionNoArgCallbacksContinuable(const QString            &worldCallbackAttribute,
		                                                  LuaBatchDispatchKind      worldCallbackKind,
		                                                  LuaCallbackEvent          worldCallbackEvent,
		                                                  LuaCallbackEvent          pluginCallbackEvent,
		                                                  std::function<void(bool)> completion);
		/**
		 * @brief Dispatches a world callback followed by the corresponding plugin callbacks.
		 * @param worldCallbackAttribute World option containing the callback function name.
		 * @param worldCallbackKind Dispatch signature used by the world callback.
		 * @param worldCallbackEvent Event identity associated with the world callback.
		 * @param pluginCallbackEvent Plugin event dispatched after the world callback.
		 * @param completion Completion receiving whether callback delivery was canceled.
		 */
		void dispatchWorldAndPluginNoArgCallbacksContinuable(const QString            &worldCallbackAttribute,
		                                                     LuaBatchDispatchKind      worldCallbackKind,
		                                                     LuaCallbackEvent          worldCallbackEvent,
		                                                     LuaCallbackEvent          pluginCallbackEvent,
		                                                     std::function<void(bool)> completion);
		/**
		 * @brief Records a completed result for a suspended runtime operation and queues its resumption.
		 * @param ticket Runtime continuation ticket.
		 * @param result Final callback result.
		 * @param resumeBeforeCausalDescendants Resume before callbacks emitted by the completed decision.
		 */
		void resolvePluginCallbackResultContinuation(quint64 ticket, const LuaBatchDispatchResult &result,
		                                             bool resumeBeforeCausalDescendants);
		/**
		 * @brief Resumes one completed runtime operation outside executor completion delivery.
		 * @param ticket Runtime continuation ticket.
		 */
		void resumePluginCallbackResultContinuation(quint64 ticket);
		void finishPluginCallbackResultContinuation(PendingPluginCallbackResultContinuation &&pending,
		                                            bool                                      cancelled);
		/**
		 * @brief Cancels one suspended runtime operation by its continuation ticket.
		 * @param ticket Runtime continuation ticket.
		 * @return `true` when a pending continuation was canceled.
		 */
		bool cancelPluginCallbackResultContinuation(quint64 ticket);
		/**
		 * @brief Cancels and removes every suspended runtime operation during shutdown.
		 */
		void cancelPluginCallbackResultContinuations();
		/**
		 * @brief Cancels queued result-dependent operations without starting new callback work.
		 */
		void cancelPendingResultOperationsForShutdown();
		/**
		 * @brief Captures the complete current runtime caller context.
		 * @return Context value that restores the captured state around deferred work.
		 */
		[[nodiscard]] RuntimeCallerContext captureRuntimeCallerContext() const;
		/**
		 * @brief Captures runtime caller state using an explicit causal outbound scope.
		 * @param causalOutboundScope Scope restored while the captured caller runs.
		 * @return Runner that restores the captured context around supplied work.
		 */
		[[nodiscard]] RuntimeCallerContext
		captureRuntimeCallerContext(const CausalOutboundScopeHandle &causalOutboundScope) const;
		/**
		 * @brief Captures caller state for independent work without retaining a logical operation or causal group.
		 * @return Context value that restores the captured ambient state around deferred work.
		 */
		[[nodiscard]] RuntimeCallerContext captureRuntimeAmbientCallerContext() const;
		/**
		 * @brief Captures ambient caller state using an explicit causal outbound scope.
		 * @param causalOutboundScope Scope restored while the captured caller runs.
		 * @return Context value that restores the captured ambient state around deferred work.
		 */
		[[nodiscard]] RuntimeCallerContext
		captureRuntimeAmbientCallerContext(const CausalOutboundScopeHandle &causalOutboundScope) const;
		/**
		 * @brief Captures command caller state without retaining the current causal group.
		 * @return Context used while a staged outbound transmission is physically written and resolved.
		 */
		[[nodiscard]] RuntimeCallerContext captureOutboundCallerContext() const;
		/**
		 * @brief Captures physical-write caller state using the authoritative connection generation.
		 * @return Context used for every fragment of the resulting packet-debug record.
		 */
		[[nodiscard]] RuntimeCallerContext captureOutgoingPacketDebugCallerContext() const;
		/**
		 * @brief Captures runtime state through the authoritative caller-context implementation.
		 * @param causalOutboundScope Scope restored while deferred work runs.
		 * @param retainCausalOutboundGroup Retain the currently active group directly when `true`.
		 * @param ambientCommandContext Exclude the active logical command operation when `true`.
		 * @param connectionCancellationState Connection generation restored for deferred work.
		 * @return Context value that restores all captured fields together.
		 */
		[[nodiscard]] RuntimeCallerContext captureRuntimeCallerContextImpl(
		    CausalOutboundScopeHandle causalOutboundScope, bool retainCausalOutboundGroup,
		    bool                                                           ambientCommandContext,
		    const std::shared_ptr<LuaCallbackConnectionCancellationState> &connectionCancellationState) const;
		void resumeLuaDeferredRuntimeMutationPlayback(
		    const std::shared_ptr<LuaDeferredRuntimeMutationPlayback> &playback,
		    std::function<void()>                                      prelude = {});
		void resumeLuaDeferredRuntimeMutationContinuation(
		    const std::shared_ptr<LuaDeferredRuntimeMutationPlayback> &playback,
		    std::function<void()>                                      continuation);
		/**
		 * @brief Runs a completed continuation inside an already active mutation playback segment.
		 * @param playback Active playback that owns the continuation.
		 * @param continuation Work to run with the playback context restored.
		 */
		void runReentrantLuaDeferredRuntimeMutationContinuation(
		    const std::shared_ptr<LuaDeferredRuntimeMutationPlayback> &playback,
		    const std::function<void()>                               &continuation);
		void releaseLuaDeferredRuntimeMutationPlayback(
		    const std::shared_ptr<LuaDeferredRuntimeMutationPlayback> &playback, bool cancelled);
		[[nodiscard]] std::shared_ptr<LuaDeferredRuntimeMutationPlayback>
		                                        activeLuaDeferredRuntimeMutationPlayback() const;
		[[nodiscard]] std::function<void(bool)> retainLuaDeferredRuntimeMutationPlayback();
		struct PendingTraceOperation
		{
				QString                   message;
				std::function<void(bool)> mutationCompletion;
				RuntimeCallerContext      callerContext;
		};
		/**
		 * @brief Starts plugin interception for one trace operation.
		 * @param operation Trace operation retained by the continuation when dispatch suspends.
		 */
		void startTraceDispatch(const PendingTraceOperation &operation);
		void cancelTraceDispatch(const PendingTraceOperation &operation, bool traceWasEnabled,
		                         quint64 traceStateRevision);
		void schedulePendingTraceOperationDrain();
		void drainPendingTraceOperations();
		/**
		 * @brief Completes one suspended trace decision and schedules the next queued trace.
		 * @param operation Trace operation awaiting a plugin handling decision.
		 * @param handled Whether a plugin handled the trace message.
		 * @param traceWasEnabled Trace-enabled state captured before callback dispatch.
		 * @param traceStateRevision Trace-state revision captured before callback dispatch.
		 */
		void completeTraceDispatch(const PendingTraceOperation &operation, bool handled, bool traceWasEnabled,
		                           quint64 traceStateRevision);
		struct PendingSoundOperation
		{
				enum class Kind
				{
					Play,
					StopAll
				};

				Kind                                kind{Kind::Play};
				int                                 buffer{0};
				QString                             fileName;
				bool                                loop{false};
				double                              volume{0.0};
				double                              pan{0.0};
				quint64                             preparationToken{0};
				std::shared_ptr<SoundEngineSession> soundSession;
				QMudSoundMuteFlag                   callerMute;
				std::function<void(int)>            completion;
		};
		struct PendingSoundPluginDecision;
		/**
		 * @brief Starts the plugin decision for one sound operation.
		 * @param operation Sound operation awaiting plugin interception.
		 * @return Immediate status, or `eOK` when completion was suspended.
		 */
		int         startSoundPluginDecision(const PendingSoundOperation &operation);
		/**
		 * @brief Applies one completed plugin sound decision.
		 * @param operation Sound operation associated with the decision.
		 * @param handled Whether a Lua plugin handled the operation.
		 * @return Final sound sta		tus.
		 */
		int         completeSoundPluginDecision(const PendingSoundOperation &operation, bool handled) const;
		/**
		 * @brief Cancels one pending plugin sound decision on the runtime thread.
		 * @param operation Sound operation whose prepared playback and completion are canceled.
		 */
		void        cancelSoundPluginDecision(const PendingSoundOperation &operation) const;
		/**
		 * @brief Completes callbacks retained by a canceled sound operation.
		 * @param operation Canceled sound operation.
		 */
		static void finishCancelledSoundOperation(const PendingSoundOperation &operation);
		struct PendingChatNoteOperation
		{
				short                     noteType{0};
				QString                   text;
				std::function<void(bool)> mutationCompletion;
				RuntimeCallerContext      callerContext;
				bool                      bypassPluginCallback{false};
		};
		struct PendingChatNoteDispatch;
		/**
		 * @brief Starts plugin interception for one chat-note operation.
		 * @param operation Chat-note operation retained by the continuation when dispatch suspends.
		 */
		void               startChatNoteDispatch(const PendingChatNoteOperation &operation);
		void               completeChatNoteDispatch(const PendingChatNoteOperation &operation, bool accepted);
		void               cancelChatNoteDispatch(const PendingChatNoteOperation &operation);
		/**
		 * @brief Completes retained mutation state for a canceled chat note.
		 * @param operation Canceled chat-note operation.
		 */
		void               finishCancelledChatNoteOperation(const PendingChatNoteOperation &operation) const;
		void               drainPendingChatNoteOperations();
		/**
		 * @brief Emits a chat note after OnPluginChatDisplay accepts it.
		 * @param text Normalized chat text.
		 */
		void               continueChatNote(const QString &text);
		/**
		 * @brief Enqueues one plugin callback command from the runtime thread.
		 * @param request Structured callback command payload.
		 * @param completion Optional callback receiving dispatch result after worker completion.
		 * @param dispatchSynchronously Use synchronous executor dispatch when `true`.
		 * @param resumeSuspendedCommandAtFront Preserve an internally suspended command's existing lane position.
		 * @param preserveLogicalOperationContext Join the callback and its mutations to the current logical operation.
		 * @return `true` when the command was accepted for dispatch.
		 */
		[[nodiscard]] bool tryQueuePluginCallbackDispatchOnRuntimeThread(
		    const LuaBatchDispatchRequest                      &request,
		    std::function<void(const LuaBatchDispatchResult &)> completion = {},
		    bool dispatchSynchronously = false, bool resumeSuspendedCommandAtFront = false,
		    bool preserveLogicalOperationContext = false);
		/**
		 * @brief Applies the current runtime action source to a callback request when no explicit source exists.
		 * @param request Callback request to update.
		 */
		void        applyCurrentCallbackContextOverrides(LuaBatchDispatchRequest &request) const;
		static void applyIncomingLineLuaObservation(LuaCallbackSnapshot                      &snapshot,
		                                            const LuaCallbackIncomingLineObservation &observation);
		/**
		 * @brief Applies the pre-send counter view retained by an OnPluginSent request.
		 * @param snapshot Snapshot to update.
		 * @param observation Pre-send counter values.
		 */
		static void applySentLuaObservation(LuaCallbackSnapshot              &snapshot,
		                                    const LuaCallbackSentObservation &observation);
		class IncomingLineLuaObservationScope final
		{
			public:
				IncomingLineLuaObservationScope(WorldRuntime                             *runtime,
				                                const LuaCallbackIncomingLineObservation &observation);
				~IncomingLineLuaObservationScope();
				IncomingLineLuaObservationScope(const IncomingLineLuaObservationScope &)            = delete;
				IncomingLineLuaObservationScope &operator=(const IncomingLineLuaObservationScope &) = delete;

			private:
				QPointer<WorldRuntime>             m_runtime;
				LuaCallbackIncomingLineObservation m_previous;
		};
		/**
		 * @brief Builds one no-argument world or plugin focus callback command.
		 * @param engines Target callback engines.
		 * @param functionName Callback function name.
		 * @param callbackEvent Actual callback event, or `LuaCallbackEvent::None` for a configured world routine.
		 * @param revalidateObservedRecipients Revalidate observed plugin recipients when `true`.
		 * @param command Output callback command.
		 * @return `true` when a dispatchable command was built.
		 */
		[[nodiscard]] bool
		     buildActiveStateNoArgCallbackCommand(const QVector<QSharedPointer<LuaCallbackEngine>> &engines,
			                                      const QString &functionName, LuaCallbackEvent callbackEvent,
			                                      bool                           revalidateObservedRecipients,
			                                      PluginCallbackDispatchCommand &command);
		/**
		 * @brief Drains queued plugin callback commands.
		 * @param completionCommandId Optional command-id barrier; `0` drains all currently queued commands.
		 */
		void drainPluginCallbackDispatchQueue(quint64 completionCommandId = 0);
		/**
		 * @brief Schedules queued draining for non-barrier plugin callback commands.
		 */
		void queuePluginCallbackDispatchDrain();
		/**
		 * @brief Appends a callback generated by the currently replayed mutation journal.
		 * @param command Causal callback-lane command to stage or queue.
		 */
		void enqueueCausalPluginCallbackCommand(PluginCallbackLaneCommand &&command);
		/**
		 * @brief Returns the queue receiving causal commands in the current scope.
		 * @return Active staged queue, or the published causal queue when no scope is open.
		 */
		[[nodiscard]] PluginCallbackLaneQueue &causalPluginCallbackCommandQueue();
		/**
		 * @brief Publishes the active journal's staged causal callbacks ahead of later lane work.
		 */
		void                                   publishCurrentCausalPluginCallbackCommands();
		/**
		 * @brief Executes one queued callback-lane command.
		 */
		void                                   processNextPluginCallbackDispatchCommand();
		/**
		 * @brief Executes one queued plugin callback command.
		 * @param command Callback command to execute.
		 */
		void processPluginCallbackDispatchCommand(PluginCallbackDispatchCommand &&command);
		/**
		 * @brief Dispatches the next recipient of an asynchronous callback continuation.
		 * @param continuation Original command, aggregate, and next-recipient position.
		 */
		void processPluginCallbackRecipientContinuation(SuspendedPluginCallbackDispatch &&continuation);
		/**
		 * @brief Applies one asynchronously completed continuation range and schedules any remainder.
		 * @param continuation Original command and aggregate carried across recipients.
		 * @param result Completed range result before deferred mutation application.
		 * @param mutationsApplied Whether the completed range's deferred mutations have already been applied.
		 * @param mutationBoundaryPublished Whether mutation playback published a recipient visibility boundary.
		 * @param callbackSnapshotPublished Whether mutation playback published a post-mutation callback snapshot.
		 */
		void handleCompletedPluginCallbackRecipientContinuation(
		    SuspendedPluginCallbackDispatch &&continuation, LuaBatchDispatchResult &&result,
		    bool mutationsApplied = false, bool mutationBoundaryPublished = false,
		    bool callbackSnapshotPublished = false);
		/**
		 * @brief Executes one queued active-state transition command.
		 * @param command Active-state transition command to execute.
		 */
		struct ActiveStateTransitionCommand;
		void processActiveStateTransitionCommand(const ActiveStateTransitionCommand &command);
		/**
		 * @brief Prepends world then plugin focus callbacks without changing activation bookkeeping.
		 * @param gained Whether to deliver focus-gained rather than focus-lost callbacks.
		 */
		void prependFocusCallbacks(bool gained);
		/**
		 * @brief Returns whether a queued lane item blocks input-critical insertion.
		 * @param command Queued lane command.
		 * @return `true` when later input-critical callbacks must stay behind it.
		 */
		[[nodiscard]] static bool
		     pluginCallbackLaneCommandBlocksInputCriticalInsertion(const PluginCallbackLaneCommand &command);
		/**
		 * @brief Starts request-scoped dispatch protections.
		 * @param command Dispatch command that may carry protected execution state.
		 */
		void beginPluginCallbackDispatchCommandGuard(PluginCallbackDispatchCommand &command);
		/**
		 * @brief Ends request-scoped dispatch protections.
		 * @param command Dispatch command that may carry protected execution state.
		 */
		void endPluginCallbackDispatchCommandGuard(PluginCallbackDispatchCommand &command);
		/**
		 * @brief Applies a completed command journal under callback-specific replay guards.
		 * @param command Command whose callback produced the journal.
		 * @param result Completed callback result whose mutations are consumed.
		 */
		enum class PluginCallbackMutationApplyOutcome : quint8
		{
			Applied,
			Cancelled,
			Failed
		};
		void applyCompletedPluginCallbackCommandMutations(
		    const PluginCallbackDispatchCommand &command, LuaBatchDispatchResult &result,
		    std::function<void(PluginCallbackMutationApplyOutcome)> completion);
		/**
		 * @brief Completes a non-suspended plugin callback dispatch command.
		 * @param command Completed dispatch command.
		 * @param result Completed dispatch result.
		 */
		void finishPluginCallbackDispatchCommand(PluginCallbackDispatchCommand &&command,
		                                         LuaBatchDispatchResult        &&result);
		/**
		 * @brief Completes cleanup and fallback delivery for a callback command discarded before execution.
		 * @param command Discarded callback command.
		 */
		void finishDiscardedPluginCallbackDispatchCommand(PluginCallbackDispatchCommand &&command);
		/**
		 * @brief Starts the terminal runtime-destruction boundary and cancels pre-existing work.
		 */
		void beginRuntimeDestruction();
		/**
		 * @brief Replaces a queued draw token only when it remains the callback-lane tail.
		 * @param request Complete latest draw request, moved into the tail on success.
		 * @param completion Completion to preserve on the coalesced command.
		 * @return `true` when the latest draw request replaced that token.
		 */
		bool tryCoalesceDrawOutputWindowRequestIntoQueueTail(LuaBatchDispatchRequest &request,
		                                                     std::function<void()>   &completion);
		/**
		 * @brief Applies and routes a completed plugin callback dispatch result.
		 * @param command Completed dispatch command.
		 * @param result Completed dispatch result before deferred mutation application.
		 * @param mutationsApplied Whether the dispatch result's deferred mutations have already been applied.
		 * @param mutationBoundaryPublished Whether mutation playback published a recipient visibility boundary.
		 * @param callbackSnapshotPublished Whether mutation playback published a post-mutation callback snapshot.
		 */
		void handleCompletedPluginCallbackDispatchCommand(PluginCallbackDispatchCommand &&command,
		                                                  LuaBatchDispatchResult        &&result,
		                                                  bool mutationsApplied          = false,
		                                                  bool mutationBoundaryPublished = false,
		                                                  bool callbackSnapshotPublished = false);
		/**
		 * @brief Applies one completed callback's mutation journal with its required callback-lane ordering.
		 * @param result Completed callback result whose mutations are consumed.
		 * @param completion Completion invoked after mutation playback finishes.
		 * @param causalOrderingDomain Ordering domain inherited by callbacks raised during mutation playback.
		 */
		void applyCompletedPluginCallbackMutations(
		    LuaBatchDispatchResult &result, std::function<void(bool)> completion = {},
		    LuaCallbackOrderingDomain causalOrderingDomain = LuaCallbackOrderingDomain::InputCritical) const;
		/**
		 * @brief Returns whether either the ordinary or causal callback queue contains work.
		 * @return `true` when a callback-lane command remains queued.
		 */
		[[nodiscard]] bool hasQueuedPluginCallbackDispatchCommands() const;
		/**
		 * @brief Stores a modal-yielded callback command until the modal result resumes it.
		 * @param command Suspended original dispatch command.
		 * @param result Suspended result carrying the modal resume id.
		 * @param nextEngineIndex Next original recipient index to dispatch after resumed engine completes.
		 */
		void storeSuspendedPluginCallbackDispatch(PluginCallbackDispatchCommand &&command,
		                                          LuaBatchDispatchResult &&result, int nextEngineIndex);
		/**
		 * @brief Posts the GUI modal request for a stored suspended callback.
		 * @param resumeId Runtime resume id associated with the suspended command.
		 * @param request Modal request to execute.
		 */
		void postLuaModalStringRequest(quint64 resumeId, LuaPendingModalStringRequest &&request);
		/**
		 * @brief Returns whether a retained command is suspended.
		 * @param commandId Dispatch command id.
		 * @return `true` when a suspended dispatch owns the command id.
		 */
		[[nodiscard]] bool hasSuspendedPluginCallbackDispatchCommand(quint64 commandId) const;
		/**
		 * @brief Cancels a suspended recipient being torn down and removes other torn-down recipients.
		 * @param engines Engines being unloaded or torn down.
		 * @param cancelLuaCoroutines Whether to queue explicit engine coroutine cancellation.
		 * @param deferredCompletions Optional destination that delays fallback delivery until a control fence ends.
		 */
		void               cancelSuspendedPluginCallbackDispatchesForEngines(
		    const QVector<QSharedPointer<LuaCallbackEngine>> &engines, bool cancelLuaCoroutines = true,
		    QVector<QSharedPointer<SuspendedPluginCallbackDispatch>> *deferredCompletions = nullptr);
		/**
		 * @brief Abandons one suspended dispatch and completes its original command with fallback.
		 * @param resumeId Runtime resume id for the suspended dispatch.
		 * @param cancelLuaCoroutine Whether to cancel the engine-owned suspended Lua coroutine.
		 */
		void finishSuspendedPluginCallbackDispatchWithFallback(quint64 resumeId, bool cancelLuaCoroutine);
		/**
		 * @brief Applies a modal resume result to its suspended original dispatch command.
		 * @param resumeId Resume id returned by the modal API.
		 * @param result Result produced by resuming the Lua coroutine.
		 */
		void handleModalResumeDispatchResult(quint64 resumeId, LuaBatchDispatchResult &&result);
		/**
		 * @brief Continues remaining recipients for a suspended callback dispatch.
		 * @param suspended Suspended original command state.
		 * @param resumeResult Result produced by the resumed recipient.
		 */
		void continueSuspendedPluginCallbackDispatch(SuspendedPluginCallbackDispatch &&suspended,
		                                             LuaBatchDispatchResult          &&resumeResult);
		/**
		 * @brief Marks a miniwindow as executing script from runtime-owned callback dispatch.
		 * @param windowName Miniwindow name.
		 */
		void beginMiniWindowCallbackScriptExecution(const QString &windowName);
		/**
		 * @brief Clears one runtime-owned miniwindow script execution mark.
		 * @param windowName Miniwindow name.
		 */
		void endMiniWindowCallbackScriptExecution(const QString &windowName);
		/**
		 * @brief Propagates the current observed plugin callback set to loaded Lua engines.
		 * @param completionBarrier Wait for worker completion when `true`.
		 */
		void propagateObservedPluginCallbacksToLuaEngines(bool completionBarrier) const;
		/**
		 * @brief Flushes the latest coalesced miniwindow mouse-move notification.
		 */
		void flushPendingMiniWindowMouseMoved();
		/**
		 * @brief Processes one already-serialized raw ingress payload.
		 * @param data Raw socket/simulated payload bytes.
		 * @param simulatedInput Whether payload entered through simulate/replay flow.
		 */
		void processRawDataPayload(const QByteArray &data, bool simulatedInput);
		/**
		 * @brief Dispatches one telnet protocol callback at its byte-stream position.
		 * @param event Parsed telnet plugin event.
		 */
		void dispatchTelnetStreamEventInStreamOrder(const TelnetProcessor::TelnetStreamEvent &event);
		/**
		 * @brief Publishes one telnet protocol notification callback.
		 * @param event Parsed telnet plugin event whose stream position is ready.
		 */
		void dispatchTelnetStreamEvent(const TelnetProcessor::TelnetStreamEvent &event);
		/**
		 * @brief Increments the total completed incoming-line count.
		 */
		void incrementTotalLinesReceived();
		[[nodiscard]] QSharedPointer<CausalOutboundGroup> acquireCausalOutboundGroup();
		void releaseCausalOutboundGroup(const QSharedPointer<CausalOutboundGroup> &group);
		[[nodiscard]] CausalOutboundScopeHandle createCausalOutboundScope(bool inheritCurrentGroup);
		/**
		 * @brief Releases one generation-checked causal outbound scope.
		 * @param scope Scope handle to release.
		 */
		void releaseCausalOutboundScope(const CausalOutboundScopeHandle &scope);
		/**
		 * @brief Resolves a mutable causal outbound scope slot.
		 * @param scope Generation-checked scope handle.
		 * @return Matching active slot, or `nullptr` for a stale handle.
		 */
		[[nodiscard]] CausalOutboundScopeSlot *
		causalOutboundScopeSlot(const CausalOutboundScopeHandle &scope);
		/**
		 * @brief Resolves an immutable causal outbound scope slot.
		 * @param scope Generation-checked scope handle.
		 * @return Matching active slot, or `nullptr` for a stale handle.
		 */
		[[nodiscard]] const CausalOutboundScopeSlot      *
		causalOutboundScopeSlot(const CausalOutboundScopeHandle &scope) const;
		void runWithCausalOutboundGroup(const QSharedPointer<CausalOutboundGroup> &group,
		                                const std::function<void()>               &work);
		[[nodiscard]] QSharedPointer<CausalOutboundGroup> currentCausalOutboundGroup() const;
		/**
		 * @brief Checks whether the restored caller belongs to an invalidated connection generation.
		 * @return `true` when connection-bound work must be discarded.
		 */
		[[nodiscard]] bool                                currentConnectionContextRejected() const noexcept;
		/**
		 * @brief Checks the connection token restored by a captured callback caller context.
		 * @return `true` when the restored callback operation belongs to an invalidated connection.
		 */
		[[nodiscard]] bool                      currentConnectionCallbackContextCancelled() const noexcept;
		/**
		 * @brief Checks whether outbound work belongs to an earlier connection or disconnect has begun.
		 * @return `true` when the current outbound request must be discarded.
		 */
		[[nodiscard]] bool                      currentOutboundContextRejected() const noexcept;
		/**
		 * @brief Stages encoded command bytes in the current causal output group.
		 * @param payload Encoded and telnet-escaped command bytes, consumed only when staged.
		 * @param triggerPriority Place bytes in the trigger-priority band when `true`.
		 * @param commandTransaction Optional command commit whose outcome follows the staged bytes.
		 * @param gmcpSession Optional native GMCP session identity validated at the physical write.
		 * @return Whether the payload was staged, should be sent immediately, or belongs to a canceled connection.
		 */
		[[nodiscard]] CausalOutboundStageResult stageCausalOutboundTransmission(
		    QByteArray &payload, bool triggerPriority,
		    const QSharedPointer<OutboundCommandTransaction> &commandTransaction = {},
		    quint64                                           gmcpSession        = 0);
		/**
		 * @brief Writes one packet and applies the shared transport accounting and notification lifecycle.
		 * @param payload Packet bytes, with protocol prerequisites already satisfied.
		 * @param commandTransaction Optional command transaction resolved by this physical write.
		 * @param gmcpSession Optional native GMCP session identity validated at the physical write.
		 * @return Bytes accepted by the socket, or a non-positive value on failure.
		 */
		qint64 writeWorldPacket(const QByteArray                                 &payload,
		                        const QSharedPointer<OutboundCommandTransaction> &commandTransaction = {},
		                        quint64                                           gmcpSession        = 0);
		/**
		 * @brief Writes pending Telnet protocol bytes without re-entering the application output boundary.
		 * @return `true` when pending protocol output is satisfied without losing the connection; `false` on
		 * failure or a non-writable graceful close, including when no protocol bytes were pending. Incoming
		 * operation validity is determined separately by its connection generation and cancellation state.
		 */
		bool   flushTelnetOutput();
		void   flushReadyCausalOutboundGroups();
		void   flushCausalOutboundGroup(const QSharedPointer<CausalOutboundGroup> &group);
		/**
		 * @brief Completes command host accounting and releases its causal transmission group.
		 * @param commandTransaction Command transaction to release.
		 */
		void   finishOutboundCommandNotification(
		    const QSharedPointer<OutboundCommandTransaction> &commandTransaction);
		/**
		 * @brief Cancels command host accounting and discards its packet-debug publication.
		 * @param commandTransaction Command commit to discard.
		 */
		void discardOutboundCommandNotification(
		    const QSharedPointer<OutboundCommandTransaction> &commandTransaction);
		/**
		 * @brief Publishes ready outgoing packet-debug records in physical write order.
		 */
		void drainOutgoingPacketDebugRecords();
		/**
		 * @brief Packet-debug data captured when one outgoing packet is accepted for writing.
		 */
		struct OutgoingPacketDebugRecord
		{
				QByteArray                                 payload;
				QDateTime                                  timestamp;
				int                                        packetNumber{0};
				qint64                                     bytesOut{0};
				RuntimeCallerContext                       callerContext;
				QSharedPointer<OutboundCommandTransaction> commandTransaction;
				QSharedPointer<CausalOutboundGroup>        causalGroup;
		};
		/**
		 * @brief Resumable publication state for one outgoing packet-debug record.
		 */
		struct OutgoingPacketDebugPublication
		{
				OutgoingPacketDebugRecord  record;
				QString                    title;
				LuaCallbackSentObservation observation;
				qsizetype                  offset{-1};
				QString                    pendingFragment;
		};
		struct PendingOutgoingPacketDebugFragment;
		/**
		 * @brief Starts or resumes publication of the active outgoing packet-debug record.
		 */
		void advanceOutgoingPacketDebugPublication();
		/**
		 * @brief Completes one outgoing packet-debug callback fragment.
		 * @param result Callback result for the fragment.
		 */
		void completeOutgoingPacketDebugFragment(const LuaBatchDispatchResult &result);
		/**
		 * @brief Completes the active packet-debug record and releases its command transaction.
		 */
		void completeOutgoingPacketDebugRecord();
		/**
		 * @brief Runs packet-debug work in the active record's captured caller context.
		 * @param work Packet-debug work to run.
		 */
		void runInOutgoingPacketDebugCallerContext(const std::function<void()> &work) const;
		/**
		 * @brief Invalidates all connection-bound asynchronous state for the previous generation.
		 */
		void invalidateConnectionGeneration();
		/**
		 * @brief Marks the last already-staged causal group as the socket-disconnect barrier.
		 * @return `true` when socket shutdown was deferred to a queued or currently flushing group.
		 */
		bool deferSocketDisconnectUntilCausalOutboundFlush() const;
		/**
		 * @brief Performs a socket disconnect deferred until staged inbound transmissions were flushed.
		 */
		void performPendingCausalOutboundSocketDisconnect() const;
		/**
		 * @brief Queues plugin for deferred installation.
		 * @param plugin Plugin instance.
		 */
		void queuePluginInstall(Plugin &plugin);
		void setPluginInstallPending(Plugin &plugin, bool pending);
		/**
		 * @brief Starts asynchronous queued installation for pending plugins.
		 */
		void installPendingPluginsAsyncDrain();
		/**
		 * @brief Continues asynchronous queued installation after a plugin callback completes.
		 * @param pendingPluginIds Ordered plugin ids still to process.
		 * @param installedAny Whether any install callback has completed in this drain.
		 */
		void continuePendingPluginInstallAsync(QVector<QString> pendingPluginIds, bool installedAny);
		/**
		 * @brief Finishes asynchronous queued installation bookkeeping.
		 * @param installedAny Whether any install callback completed in this drain.
		 */
		void finishPendingPluginInstallAsync(bool installedAny);
		/**
		 * @brief Returns whether plugin install can execute with current view metrics.
		 */
		[[nodiscard]] bool    pluginInstallViewReady() const;
		/**
		 * @brief Returns whether there is pending installation work that can block connect completion.
		 */
		[[nodiscard]] bool    hasPendingPluginInstallWork() const;
		/**
		 * @brief Runs queued committed-install completions when install pipeline is fully idle.
		 */
		void                  flushPluginInstallCommittedCompletions();
		/**
		 * @brief Schedules a deferred retry when install work is pending but view metrics are not ready yet.
		 */
		void                  schedulePendingPluginInstallRetry();
		/**
		 * @brief Returns whether current Lua-context line is buffered.
		 * @return `true` when current Lua-context line is in buffer.
		 */
		[[nodiscard]] bool    luaContextLinePresentInBuffer() const;
		/**
		 * @brief Returns effective output line-limit setting.
		 * @return Effective output line limit.
		 */
		[[nodiscard]] int     maxOutputLinesLimit() const;
		/**
		 * @brief Trims output buffer to configured line limit.
		 * @return Number of line entries removed from the head of the buffer.
		 */
		[[nodiscard]] int     enforceOutputLineLimit();
		/**
		 * @brief Returns resolved world name.
		 * @return Resolved world name.
		 */
		[[nodiscard]] QString worldName() const;
		/**
		 * @brief Returns effective local chat name.
		 * @return Local chat display name.
		 */
		QString               chatOurName();
		/**
		 * @brief Returns configured incoming chat port.
		 * @return Incoming chat port.
		 */
		[[nodiscard]] int     chatIncomingPort() const;
		/**
		 * @brief Returns best local address for chat announcements.
		 * @return Local address string.
		 */
		static QString        chatLocalAddress();
		/**
		 * @brief Returns incoming chat-call validation flag.
		 * @return `true` when incoming calls are validated.
		 */
		[[nodiscard]] bool    validateIncomingChatCalls() const;
		/**
		 * @brief Returns auto-allow incoming files setting.
		 * @return Auto-allow-files flag.
		 */
		[[nodiscard]] bool    autoAllowFiles() const;
		/**
		 * @brief Returns auto-allow snooping setting.
		 * @return Auto-allow-snooping flag.
		 */
		[[nodiscard]] bool    autoAllowSnooping() const;
		/**
		 * @brief Returns chat transfer save directory.
		 * @return Chat transfer save directory.
		 */
		[[nodiscard]] QString chatSaveDirectory() const;
		/**
		 * @brief Returns ignore chat color-codes setting.
		 * @return Ignore-chat-colours flag.
		 */
		[[nodiscard]] bool    ignoreChatColours() const;
		/**
		 * @brief Returns max chat transcript lines.
		 * @return Max chat lines.
		 */
		[[nodiscard]] int     chatMaxLines() const;
		/**
		 * @brief Returns max chat transcript bytes.
		 * @return Max chat bytes.
		 */
		[[nodiscard]] int     chatMaxBytes() const;
		/**
		 * @brief Returns default chat foreground color.
		 * @return Chat foreground color.
		 */
		[[nodiscard]] long    chatForegroundColour() const;
		/**
		 * @brief Returns default chat background color.
		 * @return Chat background color.
		 */
		[[nodiscard]] long    chatBackgroundColour() const;
		/**
		 * @brief Broadcasts chat message to matching connections.
		 * @param message Protocol message code.
		 * @param text Message payload text.
		 * @param unlessIgnoring Skip recipients that ignore sender when `true`.
		 * @param incomingOnly Send only to incoming links when `true`.
		 * @param outgoingOnly Send only to outgoing links when `true`.
		 * @param exceptId Connection id to exclude.
		 * @param group Target group filter.
		 * @param stamp Message timestamp.
		 * @return Number of recipients.
		 */
		int  sendChatMessageToAll(int message, const QString &text, bool unlessIgnoring, bool incomingOnly,
		                          bool outgoingOnly, long exceptId, const QString &group, long stamp);
		/**
		 * @brief Returns whether target chat endpoint is already connected.
		 * @param address Target host/address.
		 * @param port Target port.
		 * @param exclude Optional connection to exclude.
		 * @return `true` when a matching connection already exists.
		 */
		bool isChatAlreadyConnected(const QString &address, int port, const ChatConnection *exclude) const;
		/**
		 * @brief Returns active chat connection list.
		 * @return Active chat connections.
		 */
		[[nodiscard]] QList<ChatConnection *> chatConnections() const;
		/**
		 * @brief Returns chat connection by id.
		 * @param id Chat connection id.
		 * @return Matching chat connection pointer, or `nullptr`.
		 */
		[[nodiscard]] ChatConnection         *chatConnectionById(long id) const;
		/**
		 * @brief Removes and deletes chat connection.
		 * @param connection Chat connection pointer.
		 */
		void                                  removeChatConnection(ChatConnection *connection);
		/**
		 * @brief Calls plugin hotspot callback.
		 * @param pluginId Plugin id.
		 * @param functionName Callback function name.
		 * @param flags Mouse/keyboard flags.
		 * @param hotspotId Hotspot id.
		 * @param miniWindowName Miniwindow whose callback is executing.
		 * @param queueWhenCallbackLaneBusy Queue modal-menu hotspot callbacks instead of executing
		 * synchronously when the callback lane is already busy.
		 * @param windowAddHotspotReentryBlocked Preserve WindowAddHotspot's add-induced callback guard.
		 * @return `true` when callback succeeds.
		 */
		bool callPluginHotspotFunction(const QString &pluginId, const QString &functionName, long flags,
		                               const QString &hotspotId, const QString &miniWindowName,
		                               bool queueWhenCallbackLaneBusy      = false,
		                               bool windowAddHotspotReentryBlocked = false);
		/**
		 * @brief Emits or coalesces one miniwindow mutation notification.
		 * @param windowName Changed or removed miniwindow name.
		 * @param changes Immutable callback-snapshot components changed by the mutation.
		 * @param effects Presentation work required by the mutation.
		 */
		void
		emitMiniWindowsChangedCoalesced(const QString                       &windowName,
		                                LuaCallbackMiniWindowSnapshotChanges changes,
		                                MiniWindowChangeEffects effects = MiniWindowChangeEffect::Visual);
		/**
		 * @brief Emits/coalesces one notification for several changed miniwindows.
		 * @param windows Changed or removed miniwindows and their snapshot-change domains.
		 * @param effects Presentation work required by the accepted mutations.
		 */
		void
		emitMiniWindowsChangedCoalesced(const QHash<QString, LuaCallbackMiniWindowSnapshotChanges> &windows,
		                                MiniWindowChangeEffects effects = MiniWindowChangeEffect::Visual);
		/**
		 * @brief Applies one completed callback mutation batch on its owning runtime.
		 * @param batch Ordered mutations and causal-ordering policy.
		 * @param waitForRuntimeThread Wait for a foreign owner thread when `true`; otherwise queue there.
		 * @param completion Called with `true` after every mutation completes, or `false` when playback is
		 * cancelled.
		 */
		static void applyLuaDeferredRuntimeMutationBatch(LuaDeferredRuntimeMutationBatch &&batch,
		                                                 bool                      waitForRuntimeThread,
		                                                 std::function<void(bool)> completion = {});
		void recordCausalMapperSnapshotOperation(LuaCallbackMapperSnapshotOperation::Kind kind,
		                                         const QString &entry = QString(), bool enabled = false);
		void applyAcceptedCallbackMapperAppend(const QString &entry);
		void applyAcceptedCallbackMapperRemoveLast();
		void applyAcceptedCallbackMapperClear();
		void commitLuaCallbackMiniWindowStates(
		    QHash<QString, MiniWindow> windows, const QSet<QString> &removedWindowNames,
		    const QSet<QString> &replacedWindowNames, MiniWindowHotspotInstanceMap addedHotspots,
		    const QHash<QString, LuaCallbackMiniWindowSnapshotChanges> &changesByWindow,
		    const QHash<QString, QSharedPointer<const MiniWindow>>     &baseWindowsByName,
		    const QSet<QString>                                        &presentationChangedWindowNames,
		    const MiniWindowHotspotMutationMap                         &hotspotMutations                = {},
		    const QSet<QString>                                        &forceDeltaMergeWindowNames      = {},
		    const QHash<QString, QSet<QString>>                        &mutatedFontIdsByWindow          = {},
		    const QHash<QString, QSet<QString>>                        &mutatedImageIdsByWindow         = {},
		    const QHash<QString, QVector<LuaCallbackMiniWindowResizeMutation>> &resizeMutationsByWindow = {},
		    const QHash<QString, LuaCallbackMiniWindowCreateMutation>          &createMutationsByWindow = {},
		    MiniWindowCommitOutcomeMap                                         *outcomes = nullptr);
		void patchLuaCallbackMiniWindowSnapshot(const QString                       &windowName,
		                                        LuaCallbackMiniWindowSnapshotChanges changes);
		/** Queues exact added-hotspot identities for one post-layout hover check. */
		void requestMiniWindowAddedHotspotHoverChecks(MiniWindowHotspotInstanceMap addedHotspots);
		/** Queues one exact added-hotspot identity for a post-layout hover check. */
		void requestMiniWindowAddedHotspotHoverCheck(const QString &windowName, const QString &hotspotId,
		                                             quint64 instanceId);
		/** Posts the coalesced added-hotspot hover check after pending layout work. */
		void scheduleMiniWindowAddedHotspotHoverCheck();
		/** Reconciles tooltip and cursor ownership after one hotspot mutation. */
		void reconcileMiniWindowHotspotInteractionAfterMutation(const QString &windowName,
		                                                        const QString &hotspotId,
		                                                        quint64        previousInstanceId,
		                                                        const QString &previousTooltip) const;
		/**
		 * @brief Calls world hotspot callback.
		 * @param functionName Callback function name.
		 * @param flags Mouse/keyboard flags.
		 * @param hotspotId Hotspot id.
		 * @param miniWindowName Miniwindow whose callback is executing.
		 * @param queueWhenCallbackLaneBusy Queue modal-menu hotspot callbacks instead of executing
		 * synchronously when the callback lane is already busy.
		 * @param windowAddHotspotReentryBlocked Preserve WindowAddHotspot's add-induced callback guard.
		 * @return `true` when callback succeeds.
		 */
		bool callWorldHotspotFunction(const QString &functionName, long flags, const QString &hotspotId,
		                              const QString &miniWindowName, bool queueWhenCallbackLaneBusy = false,
		                              bool windowAddHotspotReentryBlocked = false);
		/**
		 * @brief Saves one plugin state snapshot.
		 * @param pluginId Stable identifier of the plugin to save.
		 * @param scripted Scripted-save flag.
		 * @param finalSave Make the final snapshot immediately eligible without waiting for I/O.
		 * @return API status code.
		 */
		int  savePluginStateForPlugin(const QString &pluginId, bool scripted, bool finalSave = false);
		/**
		 * @brief Completes the ordered save callback and queues its owning state.
		 * @param pluginId Canonical plugin identity.
		 * @param scripted Whether the save is explicit.
		 * @param completion Optional capture completion, independent of disk I/O.
		 * @param finalSave Make the final snapshot immediately eligible without waiting for I/O.
		 */
		void savePluginStateForPluginContinuable(const QString &pluginId, bool scripted,
		                                         std::function<void(int)> completion, bool finalSave = false);
		/**
		 * @brief Resolves the authoritative variable map for a plugin or native shim.
		 * @param pluginId Plugin identifier or supported native shim name.
		 * @param resolvedPluginId Optional output canonical plugin identifier.
		 * @return Variable map, or `nullptr` when the plugin is unavailable.
		 */
		[[nodiscard]] const QMudVariableMapUtils::Store *
		pluginVariableStore(const QString &pluginId, QString *resolvedPluginId = nullptr) const;
		/**
		 * @brief Resolves the mutable authoritative variable map for a plugin or native shim.
		 * @param pluginId Plugin identifier or supported native shim name.
		 * @param resolvedPluginId Optional output canonical plugin identifier.
		 * @return Variable map, or `nullptr` when the plugin is unavailable.
		 */
		[[nodiscard]] QMudVariableMapUtils::Store *pluginVariableStore(const QString &pluginId,
		                                                               QString *resolvedPluginId = nullptr);
		/**
		 * @brief Merges LuaAudio's persisted plugin variables into a variable map.
		 * @param variables Variable map receiving persisted values.
		 * @param error Optional output parse error.
		 * @return `true` when no state file exists or its variables were loaded successfully.
		 */
		[[nodiscard]] bool loadLuaAudioStateVariables(QMudVariableMapUtils::Store &variables,
		                                              QString                     *error = nullptr) const;
		/**
		 * @brief Replaces LuaAudio's authoritative variables and restores variable-backed runtime settings.
		 * @param variables Replacement variables.
		 */
		void               replaceLuaAudioVariables(QMudVariableMapUtils::Store variables);
		/**
		 * @brief Validates a request and enters its callback-recursion guard.
		 * @param pluginId Requested plugin identifier.
		 * @param scripted Whether this is an explicit save.
		 * @param resolvedPluginId Receives canonical plugin identity.
		 * @param callbackEngine Receives the original callback owner.
		 * @param revision Receives ordered save identity on acceptance.
		 * @return Early status, or no value when capture should continue.
		 */
		[[nodiscard]] std::optional<int>
		     preparePluginStateSave(const QString &pluginId, bool scripted, QString &resolvedPluginId,
			                        QSharedPointer<LuaCallbackEngine> &callbackEngine, quint64 &revision);
		/**
		 * @brief Captures and queues state belonging to the original save callback owner.
		 * @param resolvedPluginId Canonical plugin identifier.
		 * @param callbackEngine Original engine, or empty for native state.
		 * @param revision Save order assigned before callback execution.
		 * @param finalSave Make this captured snapshot immediately eligible.
		 * @return Request acceptance status.
		 */
		int  finishPluginStateSave(const QString                           &resolvedPluginId,
		                           const QSharedPointer<LuaCallbackEngine> &callbackEngine, quint64 revision,
		                           bool finalSave);
		/**
		 * @brief Generates a missing world identity through the authoritative attribute mutation path.
		 */
		void ensureWorldUniqueId();
		/**
		 * @brief Captures and writes current world data after save callbacks have completed.
		 * @param fileName Destination world file path.
		 * @param error Optional output error message.
		 * @return True when persistence succeeded.
		 */
		bool saveWorldFileAfterCallbacks(const QString &fileName, QString *error);

		void continueSaveWorldFileAsync(const QString                             &fileName,
		                                std::function<void(bool, const QString &)> completion);
		/**
		 * @brief Sorts plugins by sequence ordering.
		 */
		void sortPluginsBySequence();
		/**
		 * @brief Returns log-rotation size threshold.
		 * @return Rotation threshold in bytes.
		 */
		[[nodiscard]] qint64  logRotateLimitBytes() const;
		/**
		 * @brief Returns whether rotated logs should be gzipped.
		 * @return `true` when gzip is enabled for rotated logs.
		 */
		[[nodiscard]] bool    logRotateGzipEnabled() const;
		/**
		 * @brief Builds rotated log filename.
		 * @param previousFileName Current log filename.
		 * @return Rotated log filename.
		 */
		[[nodiscard]] QString buildRotatedLogFileName(const QString &previousFileName) const;
		/**
		 * @brief Compresses file to gzip and replaces original.
		 * @param sourceFileName Source file path.
		 * @param errorMessage Optional output error message.
		 * @return `true` when compression succeeds.
		 */
		bool                  gzipFileInPlace(const QString &sourceFileName, QString *errorMessage) const;
		/**
		 * @brief Collects a logging diagnostic or presents it using the normal logging behavior.
		 * @param message Diagnostic text in occurrence order.
		 */
		void                  reportLogDiagnostic(const QString &message) const;
		/**
		 * @brief Performs log rotation if configured threshold was reached.
		 * @return API status code.
		 */
		int                   rotateLogFile();
		struct SavePluginSnapshot
		{
				QMap<QString, QString> attributes;
				QString                source;
				bool                   global{false};
				std::optional<int>     dispatchSequenceOverride;
		};
		/**
		 * @brief Runtime-owned collection whose persistence is controlled by a default override.
		 */
		enum class PersistedRuntimeCollection
		{
			Triggers,
			Aliases,
			Timers,
			Macros,
			Colours
		};
		struct SaveSnapshot
		{
				QString                           targetFilePath;
				QString                           startupDirectory;
				QString                           worldFilePath;
				QString                           pluginsDirectory;
				QMap<QString, QString>            worldAttributes;
				QMap<QString, QString>            worldMultilineAttributes;
				QMudGmcp::MergeOverrides          gmcpMergeOverrides;
				QList<Include>                    includes;
				QList<Trigger>                    triggers;
				QList<Alias>                      aliases;
				QList<Timer>                      timers;
				QList<Macro>                      macros;
				QMudVariableMapUtils::VariableMap variables;
				QList<Colour>                     colours;
				QList<Keypad>                     keypadEntries;
				QList<PrintingStyle>              printingStyles;
				QList<SavePluginSnapshot>         plugins;
				bool                              serializeRuntimeTriggers{true};
				bool                              serializeRuntimeAliases{true};
				bool                              serializeRuntimeTimers{true};
				bool                              serializeRuntimeMacros{true};
				bool                              serializeRuntimeColours{true};
		};
		/**
		 * @brief Returns whether a runtime collection belongs in the world file.
		 * @param collection Runtime collection being queried.
		 * @return `true` when the live runtime collection is persistent world data.
		 */
		[[nodiscard]] bool shouldSerializeRuntimeCollection(PersistedRuntimeCollection collection) const;
		/**
		 * @brief Marks a persistent runtime collection as modified when its default override is disabled.
		 * @param collection Runtime collection that changed.
		 */
		void               markRuntimeCollectionModified(PersistedRuntimeCollection collection);
		/**
		 * @brief Builds immutable snapshot of current savable state.
		 * @param fileName Target world file name.
		 * @return Snapshot of current save state.
		 */
		[[nodiscard]] SaveSnapshot buildSaveSnapshot(const QString &fileName) const;
		/**
		 * @brief Compares live state with save snapshot.
		 * @param snapshot Snapshot to compare with.
		 * @return `true` when live state matches snapshot.
		 */
		[[nodiscard]] bool         saveStateMatchesSnapshot(const SaveSnapshot &snapshot) const;
		/**
		 * @brief Serializes snapshot to XML world file.
		 * @param snapshot Snapshot to write.
		 * @param error Optional output error message.
		 * @return `true` when write succeeds.
		 */
		static bool                writeSaveSnapshot(const SaveSnapshot &snapshot, QString *error);
		struct MxpTagFrame
		{
				QByteArray          tag;
				int                 contentStart{0};
				QString             variableName;
				QVector<QByteArray> closeTags;
		};
		struct MxpOpenTag
		{
				QByteArray tag;
				bool       openedSecure{false};
				bool       noReset{false};
		};
		/**
		 * @brief Executes a parsed MSP command through the existing sound session.
		 * @param command Validated protocol command.
		 */
		void executeNativeMspCommand(const QMudMspProtocol::Command &command);
		/**
		 * @brief Parses and executes one accepted MXP SOUND or MUSIC tag.
		 * @param tag Lowercase MXP tag name.
		 * @param attributes Decoded MXP attributes keyed by lowercase names and positions.
		 */
		void executeMxpSoundTag(const QByteArray &tag, const QMap<QString, QString> &attributes);
		/**
		 * @brief Executes one protocol-independent native sound request.
		 * @param request Validated sound request from its owning protocol parser.
		 */
		void executeNativeSoundRequest(const QMudNativeSoundRequest &request) const;
		/**
		 * @brief Stops active MSP sound and music without changing Telnet negotiation state.
		 */
		void stopNativeMspPlayback() const;
		/**
		 * @brief Stops native protocol playback and clears connection-scoped download defaults.
		 */
		void resetNativeProtocolSoundState();
		struct ResolvedOutputColourCache
		{
				bool            valid{false};
				QVector<QColor> normalAnsi;
				QVector<QColor> boldAnsi;
				QVector<QColor> customText;
				QVector<QColor> customBack;
				QString         defaultFore;
				QString         defaultBack;
		};

		/**
		 * @brief Marks the lazily resolved output-color cache stale.
		 */
		void                                           invalidateResolvedOutputColourCache() const;
		[[nodiscard]] const ResolvedOutputColourCache &resolvedOutputColourCache() const;

		QMap<QString, QString>                         m_worldAttributes;
		QMudGmcp::MergeOverrides                       m_gmcpMergeOverrides;
		QMap<QString, QString>                         m_worldMultilineAttributes;
		const quint64                                  m_openSequence;
		std::atomic<qint64>                            m_scriptTimeNanos{0};
		unsigned short                                 m_noteStyle{0};
		QMap<long, long>                               m_colourTranslationMap;
		bool                                           m_notesInRgb{false};
		int                                            m_noteTextColour{kSameColour};
		long                                           m_noteColourFore{0xFFFFFF};
		long                                           m_noteColourBack{0x000000};
		int                                            m_worldFileVersion{0};
		QString                                        m_qmudVersion;
		QDateTime                                      m_dateSaved;
		WorldSocketService                            *m_socket{nullptr};
		WorldView                                     *m_view{nullptr};
		QMetaObject::Connection                        m_viewDestroyedConnection;
		quint64                                        m_viewBindingGeneration{0};
		long                                           m_backgroundColour{0};
		QImage                                         m_backgroundImage;
		QImage                                         m_foregroundImage;
		QString                                        m_backgroundImageName;
		QString                                        m_foregroundImageName;
		int                                            m_backgroundImageMode{0};
		int                                            m_foregroundImageMode{0};
		TelnetProcessor                                m_telnet;

		int                                            m_triggerCount{0};
		int                                            m_aliasCount{0};
		int                                            m_timerCount{0};
		quint64                                        m_aliasRuleGeneration{0};
		quint64                                        m_aliasStructureMutationSerial{0};
		quint64                                        m_timerStructureMutationSerial{0};
		enum class RuntimeLocationKind : quint8
		{
			Plugin,
			Trigger,
			Alias,
			Timer
		};
		struct RuntimeLocationSlot
		{
				quint32             generation{1};
				RuntimeLocationKind kind{RuntimeLocationKind::Alias};
				quint64             runtimeId{0};
				quint64             ownerPluginLocationHandle{0};
				int                 index{-1};
				bool                alive{false};
		};
		QVector<RuntimeLocationSlot>                               m_runtimeLocationSlots;
		QVector<quint32>                                           m_freeRuntimeLocationSlots;
		int                                                        m_macroCount{0};
		int                                                        m_variableCount{0};
		int                                                        m_colourCount{0};
		int                                                        m_keypadCount{0};
		int                                                        m_printingStyleCount{0};
		int                                                        m_pluginCount{0};
		int                                                        m_includeCount{0};
		quint64                                                    m_triggerRuleGeneration{0};
		QMudAnsiStreamState                                        m_ansiStreamState;
		AnsiRenderState                                            m_ansiRenderState;
		QByteArray                                                 m_streamUtf8Carry;
		bool                                                       m_streamUtf8DecoderEnabled{false};
		QString                                                    m_streamLegacyEncodingName;
		QStringDecoder                                             m_streamLegacyDecoder;
		mutable ResolvedOutputColourCache                          m_resolvedOutputColourCache;
		MxpStyleState                                              m_mxpRenderStyle;
		QVector<MxpStyleFrame>                                     m_mxpRenderStack;
		QVector<QByteArray>                                        m_mxpRenderBlockStack;
		bool                                                       m_mxpRenderLinkOpen{false};
		int                                                        m_mxpRenderPreDepth{0};
		QString                                                    m_partialLineText;
		QVector<StyleSpan>                                         m_partialLineSpans;
		std::optional<LineEntry>                                   m_luaCurrentLineMetadata;
		bool                                                       m_luaCurrentLineBookmarked{false};
		bool                                                       m_partialLineServerSideWrapActive{false};
		bool                                                       m_pendingCarriageReturnOverwrite{false};
		quint64                                                    m_incomingPartialLineRevision{0};

		QList<Trigger>                                             m_triggers;
		QList<Alias>                                               m_aliases;
		QList<Timer>                                               m_timers;
		QStringList                                                m_recentLines;
		StopTriggerEvaluation                                      m_stopTriggerEvaluation{KeepEvaluating};
		QMap<QString, QStringList>                                 m_triggerWildcards;
		QMap<QString, QMap<QString, QString>>                      m_triggerNamedWildcards;
		QMap<QString, QStringList>                                 m_aliasWildcards;
		QMap<QString, QMap<QString, QString>>                      m_aliasNamedWildcards;
		QList<Macro>                                               m_macros;
		QMudVariableMapUtils::VariableMap                          m_variables;
		QMap<QString, ArrayEntry>                                  m_arrays;
		QMap<QString, DatabaseEntry>                               m_databases;
		QList<Colour>                                              m_colours;
		QList<Keypad>                                              m_keypadEntries;
		QList<PrintingStyle>                                       m_printingStyles;
		QTcpServer                                                *m_chatServer{nullptr};
		QMap<long, ChatConnection *>                               m_chatConnections;
		long                                                       m_nextChatId{0};
		QString                                                    m_lastChatMessageSent;
		QString                                                    m_lastChatGroupMessageSent;
		QDateTime                                                  m_lastChatMessageTime;
		QDateTime                                                  m_lastChatGroupMessageTime;
		QList<Plugin>                                              m_plugins;
		QMudVariableMapUtils::Store                                m_luaAudioVariables;
		QSet<QString>                                              m_observedPluginCallbacks;
		QHash<QString, quint64>                                    m_observedPluginCallbackQueryGeneration;
		quint64                                                    m_observedPluginCallbackGeneration{1};
		QHash<QString, int>                                        m_pluginCallbackPresenceCounts;
		QHash<QString, QVector<int>>                               m_pluginCallbackRecipientIndices;
		QHash<QString, QVector<QSharedPointer<LuaCallbackEngine>>> m_pluginCallbackRecipientEngines;
		QHash<QString, QVector<QSharedPointer<LuaCallbackEngine>>> m_pluginCallbackExecutableViews;
		quint64                                                    m_pluginCallbackPresenceRevision{1};
		quint64                                                    m_pluginCallbackEligibilityRevision{1};
		QSet<QString>                                              m_observedPluginCallbacksPendingWarmup;
		bool                          m_observedPluginCallbackPropagationInFlight{false};
		bool                          m_observedPluginCallbackPropagationQueued{false};
		QHash<QString, QSet<QString>> m_pluginObservedCallbackPresenceById;
		QHash<QString, QSet<QString>> m_pendingPluginObservedCallbackPresenceById;
		QHash<QString, QSet<QString>> m_pluginLuaFunctionCatalogById;
		QHash<QString, QSet<QString>> m_pendingPluginLuaFunctionCatalogById;
		mutable QMutex                m_pluginObservedCallbackPresenceMutex;
		int                           m_pluginCallbackPresencePluginCount{-1};
		bool                          m_pluginCallbackPresenceDirty{true};
		std::atomic_bool              m_pluginCallbackPresenceInvalidateQueued{false};
		std::atomic_bool              m_pluginCallbackPresencePublicationQueued{false};
		struct CausalPluginCallbackSnapshotRevision
		{
				QSharedPointer<const LuaCallbackSnapshot>             before;
				QSharedPointer<const LuaCallbackSnapshot>             after;
				std::shared_ptr<CausalPluginCallbackSnapshotRevision> next;
				QVector<LuaCallbackMapperSnapshotOperation>           mapperOperations;
				QVector<LuaCallbackArrayMutation>                     arrayMutations;
				LuaCallbackMiniWindowCausalMutations                  miniWindowMutations;
				LuaCallbackMiniWindowPresentationMutations            miniWindowPresentationMutations;
				LuaCallbackRuntimeCounterUpdates                      runtimeCounterUpdates;
				LuaCallbackSoundPresentationSnapshot                  soundMutations;
				RuntimeCountersSnapshot                               runtimeCountersBefore;
				bool                                                  hasRuntimeCountersBefore{false};
				LuaCallbackEntityMutations                            entityMutations;
				LuaCallbackEntityResetSlots                           entityResetSlots;
				quint32                                               stableDomainMask{0};
				quint32                                               fullStableDomainMask{0};
				QHash<LuaCallbackStableSnapshotDomain, QSet<LuaCallbackStableCausalPatch>>
				    scopedStableSnapshotPatches;
				QHash<LuaCallbackStableSnapshotDomain, LuaCallbackTargetedRulePatches> targetedRulePatches;
				std::shared_ptr<const LuaCallbackPreparedCausalSnapshotDelta>          preparedDelta;
		};
		/**
		 * @brief Captures causal runtime counters before a callback mutation segment.
		 * @param revision Revision receiving the initial counter snapshot.
		 */
		void beginCausalRuntimeCounterCapture(CausalPluginCallbackSnapshotRevision &revision) const;
		/**
		 * @brief Records causal runtime-counter changes after a callback mutation segment.
		 * @param revision Revision whose initial snapshot is compared and finalized.
		 */
		void finishCausalRuntimeCounterCapture(CausalPluginCallbackSnapshotRevision &revision) const;
		/**
		 * @brief Captures the runtime counters whose mutations participate in causal replay.
		 * @return Current causal runtime-counter values.
		 */
		[[nodiscard]] RuntimeCountersSnapshot causalRuntimeCountersSnapshot() const;
		struct PluginCallbackLaneQueueHandle
		{
				PluginCallbackLaneQueue     *owner{nullptr};
				PluginCallbackLaneQueueNode *node{nullptr};
		};
		struct PendingPartialLineDispatchState
		{
				std::shared_ptr<PluginCallbackLaneQueueHandle> queueHandle;
				quint64                                        partialLineRevision{0};
				bool                                           causalMutationPlayback{false};
				bool                                           started{false};
		};
		struct PluginCallbackDispatchCommand
		{
				quint64                   id{0};
				LuaBatchDispatchRequest   request;
				LuaCallbackOrderingDomain orderingDomain{LuaCallbackOrderingDomain::InputCritical};
				QVector<QSharedPointer<LuaCallbackEngine>>                   recipientDispatchView;
				quint64                                                      recipientDispatchViewRevision{0};
				PluginCallbackDispatchOptions                                options;
				std::function<void(const LuaBatchDispatchResult &)>          completion;
				QVector<std::function<void(const LuaBatchDispatchResult &)>> coalescedCompletions;
				RuntimeCallerContext                                         callerContext;
				QSharedPointer<IncomingPresentationWork>                     incomingPresentationWork;
				CausalOutboundScopeHandle                                    causalOutboundScope;
				bool                                                         ownsCausalOutboundScope{false};
				qint64                                                       enqueuedAtNs{0};
				int                                                          queueDepthAtEnqueue{0};
				bool miniWindowExecutionGuardActive{false};
				bool drawOutputWindowExecutionGuardActive{false};
				std::shared_ptr<CausalPluginCallbackSnapshotRevision> causalSnapshotRevision;
				bool                                                  recipientDispatchStarted{false};
				quint64                                               recipientEligibilityRevisionAtStart{0};
				quint64                                               promotedOutputAnchorStreamId{0};
				std::shared_ptr<LuaCallbackOutputAnchorState>         promotedOutputAnchorState;
				std::shared_ptr<PendingPartialLineDispatchState>      partialLineState;
				std::shared_ptr<LuaCallbackConnectionCancellationState> connectionCancellationState;
				std::shared_ptr<LuaCallbackRuntimeLifetimeState>        runtimeLifetimeState;
				bool                                         permittedDuringRuntimeDestruction{false};
				bool                                         strictOrderingFence{false};
				QSharedPointer<LuaEngineControlCommandState> engineControlState;
		};
		struct ActiveStateTransitionCommand
		{
				quint64 id{0};
				bool    active{false};
				qint64  enqueuedAtNs{0};
				int     queueDepthAtEnqueue{0};
		};
		struct SuspendedPluginCallbackDispatch
		{
				enum class ResumeState : quint8
				{
					Stored,
					ResumeQueued,
					ResumeInFlight
				};

				PluginCallbackDispatchCommand                                  command;
				LuaBatchDispatchResult                                         partialResult;
				QString                                                        pluginId;
				std::function<void(WorldRuntime &, std::function<void(bool)>)> runtimeOperation;
				std::function<void(WorldRuntime &, const QString &)>           beforeRuntimeResumeCallback;
				quint64                                                        engineModalResumeId{0};
				int                                                            nextEngineIndex{0};
				bool        recaptureSnapshotBeforeNextRecipient{false};
				bool        refreshSnapshotBeforeResume{false};
				ResumeState resumeState{ResumeState::Stored};
				bool        internalImmediateResume{false};
				LuaCallbackConnectionCancellationState::RegistrationId connectionCancellationRegistration{0};
		};
		struct LuaEngineControlCommandState
		{
				QVector<QSharedPointer<SuspendedPluginCallbackDispatch>> cancelledSuspendedDispatches;
		};
		struct PendingPluginCallbackResultContinuation
		{
				QSharedPointer<LuaCallbackResultContinuation>           continuation;
				LuaBatchDispatchResult                                  result;
				LuaBatchDispatchResult                                  fallback;
				RuntimeCallerContext                                    callerContext;
				std::shared_ptr<LuaDeferredRuntimeMutationPlayback>     mutationPlayback;
				std::shared_ptr<LuaCallbackConnectionCancellationState> connectionCancellationState;
				bool                                                    resolved{false};
		};
		struct PendingTraceDispatch;
		struct PluginCallbackLaneCommand
		{
				enum class Kind
				{
					CallbackDispatch,
					RecipientContinuation,
					ResultContinuation,
					ActiveStateTransition,
					ApplicationFocusNotification
				};

				Kind                                            kind{Kind::CallbackDispatch};
				PluginCallbackDispatchCommand                   callback;
				QSharedPointer<SuspendedPluginCallbackDispatch> recipientContinuation;
				quint64                                         resultContinuationTicket{0};
				ActiveStateTransitionCommand                    activeState;
				bool                                            focusGained{false};
		};
		struct PluginCallbackMutationPlaybackContext
		{
				LuaCallbackEvent          event{LuaCallbackEvent::None};
				LuaCallbackOrderingDomain orderingDomain{LuaCallbackOrderingDomain::InputCritical};
		};
		using PluginCallbackLaneQueueStorage = std::list<PluginCallbackLaneQueueNode>;
		struct PluginCallbackLaneQueueNode
		{
				PluginCallbackLaneCommand                    command;
				PluginCallbackLaneQueueStorage::iterator     position;
				PluginCallbackLaneQueueNode                 *previousNonBlocking{nullptr};
				PluginCallbackLaneQueueNode                 *nextNonBlocking{nullptr};
				std::weak_ptr<PluginCallbackLaneQueueHandle> handle;
				bool                                         blocksInputCriticalInsertion{true};
				bool                                         strictOrderingFence{false};
		};
		struct PluginCallbackLaneQueue
		{
				class iterator
				{
					public:
						using iterator_category = std::bidirectional_iterator_tag;
						using value_type        = PluginCallbackLaneCommand;
						using difference_type   = std::ptrdiff_t;
						using pointer           = PluginCallbackLaneCommand *;
						using reference         = PluginCallbackLaneCommand &;

						reference operator*() const
						{
							return m_iterator->command;
						}
						pointer operator->() const
						{
							return &m_iterator->command;
						}
						iterator &operator++()
						{
							++m_iterator;
							return *this;
						}
						iterator operator++(int)
						{
							iterator previous = *this;
							++(*this);
							return previous;
						}
						iterator &operator--()
						{
							--m_iterator;
							return *this;
						}
						iterator operator--(int)
						{
							iterator previous = *this;
							--(*this);
							return previous;
						}
						friend bool operator==(const iterator &, const iterator &) = default;

					private:
						friend struct PluginCallbackLaneQueue;
						explicit iterator(PluginCallbackLaneQueueStorage::iterator position)
						    : m_iterator(position)
						{
						}
						PluginCallbackLaneQueueStorage::iterator m_iterator;
				};
				class const_iterator
				{
					public:
						using iterator_category = std::bidirectional_iterator_tag;
						using value_type        = PluginCallbackLaneCommand;
						using difference_type   = std::ptrdiff_t;
						using pointer           = const PluginCallbackLaneCommand *;
						using reference         = const PluginCallbackLaneCommand &;

						reference operator*() const
						{
							return m_iterator->command;
						}
						pointer operator->() const
						{
							return &m_iterator->command;
						}
						const_iterator &operator++()
						{
							++m_iterator;
							return *this;
						}
						const_iterator operator++(int)
						{
							const_iterator previous = *this;
							++(*this);
							return previous;
						}
						const_iterator &operator--()
						{
							--m_iterator;
							return *this;
						}
						const_iterator operator--(int)
						{
							const_iterator previous = *this;
							--(*this);
							return previous;
						}
						friend bool operator==(const const_iterator &, const const_iterator &) = default;

					private:
						friend struct PluginCallbackLaneQueue;
						explicit const_iterator(PluginCallbackLaneQueueStorage::const_iterator position)
						    : m_iterator(position)
						{
						}
						PluginCallbackLaneQueueStorage::const_iterator m_iterator;
				};

				explicit PluginCallbackLaneQueue(
				    bool                      stagedCausal         = false,
				    LuaCallbackOrderingDomain stagedOrderingDomain = LuaCallbackOrderingDomain::InputCritical)
				    : m_stagedCausal(stagedCausal), m_stagedOrderingDomain(stagedOrderingDomain)
				{
				}
				~PluginCallbackLaneQueue();
				PluginCallbackLaneQueue(const PluginCallbackLaneQueue &)            = delete;
				PluginCallbackLaneQueue &operator=(const PluginCallbackLaneQueue &) = delete;
				PluginCallbackLaneQueue(PluginCallbackLaneQueue &&)                 = delete;
				PluginCallbackLaneQueue &operator=(PluginCallbackLaneQueue &&)      = delete;

				[[nodiscard]] bool       empty() const noexcept
				{
					return m_commands.empty();
				}
				[[nodiscard]] bool isEmpty() const noexcept
				{
					return empty();
				}
				[[nodiscard]] qsizetype size() const noexcept
				{
					return static_cast<qsizetype>(m_commands.size());
				}
				[[nodiscard]] bool isStagedCausal() const noexcept
				{
					return m_stagedCausal;
				}
				[[nodiscard]] LuaCallbackOrderingDomain stagedOrderingDomain() const noexcept
				{
					return m_stagedOrderingDomain;
				}
				[[nodiscard]] iterator begin() noexcept
				{
					return iterator(m_commands.begin());
				}
				[[nodiscard]] iterator end() noexcept
				{
					return iterator(m_commands.end());
				}
				[[nodiscard]] const_iterator begin() const noexcept
				{
					return const_iterator(m_commands.cbegin());
				}
				[[nodiscard]] const_iterator end() const noexcept
				{
					return const_iterator(m_commands.cend());
				}
				[[nodiscard]] const_iterator constBegin() const noexcept
				{
					return begin();
				}
				[[nodiscard]] const_iterator constEnd() const noexcept
				{
					return end();
				}
				[[nodiscard]] PluginCallbackLaneCommand &front()
				{
					return m_commands.front().command;
				}
				[[nodiscard]] const PluginCallbackLaneCommand &front() const
				{
					return m_commands.front().command;
				}
				[[nodiscard]] PluginCallbackLaneCommand &back()
				{
					return m_commands.back().command;
				}
				[[nodiscard]] const PluginCallbackLaneCommand &back() const
				{
					return m_commands.back().command;
				}
				[[nodiscard]] bool
				isLast(const std::shared_ptr<PluginCallbackLaneQueueHandle> &handle) const noexcept
				{
					return handle && handle->owner == this && handle->node && !m_commands.empty() &&
					       &m_commands.back() == handle->node;
				}

				std::shared_ptr<PluginCallbackLaneQueueHandle> append(PluginCallbackLaneCommand command,
				                                                      bool blocksInputCriticalInsertion);
				std::shared_ptr<PluginCallbackLaneQueueHandle>
				appendStrictOrderingFence(PluginCallbackLaneCommand command);
				std::shared_ptr<PluginCallbackLaneQueueHandle> prepend(PluginCallbackLaneCommand command,
				                                                       bool blocksInputCriticalInsertion);
				std::shared_ptr<PluginCallbackLaneQueueHandle>
				insertBeforeFirstNonBlocking(PluginCallbackLaneCommand command);
				std::shared_ptr<PluginCallbackLaneQueueHandle>
				insertAtFirstNonBlocking(PluginCallbackLaneCommand command);
				[[nodiscard]] PluginCallbackLaneCommand takeFirst();
				[[nodiscard]] std::optional<PluginCallbackLaneCommand>
				     remove(const std::shared_ptr<PluginCallbackLaneQueueHandle> &handle);
				void prependAllBlockingFrom(PluginCallbackLaneQueue &source);
				void prependAllNonBlockingFrom(PluginCallbackLaneQueue &source);
				void clear();

			private:
				std::shared_ptr<PluginCallbackLaneQueueHandle>
				            insert(PluginCallbackLaneQueueStorage::const_iterator position,
							       PluginCallbackLaneCommand command, bool blocksInputCriticalInsertion,
							       bool prependNonBlockingIndex);
				void        unlinkNonBlocking(PluginCallbackLaneQueueNode &node);
				/**
				 * @brief Detaches a queue node's externally held removal handle.
				 * @param node Queue node whose handle is invalidated.
				 */
				static void invalidateHandle(PluginCallbackLaneQueueNode &node);

				PluginCallbackLaneQueueStorage m_commands;
				PluginCallbackLaneQueueNode   *m_firstNonBlocking{nullptr};
				PluginCallbackLaneQueueNode   *m_lastNonBlocking{nullptr};
				PluginCallbackLaneQueueNode   *m_lastStrictOrderingFence{nullptr};
				PluginCallbackLaneQueueNode   *m_firstNonBlockingAfterLastStrictOrderingFence{nullptr};
				bool                           m_stagedCausal{false};
				LuaCallbackOrderingDomain m_stagedOrderingDomain{LuaCallbackOrderingDomain::InputCritical};
		};
		struct RawIngressPayload
		{
				quint64                                                 operationId{0};
				quint64                                                 connectionEpoch{0};
				QByteArray                                              data;
				WorldSocketInputMetadata                                metadata;
				RawIngressSource                                        source{RawIngressSource::Network};
				std::function<void(bool)>                               mutationCompletion;
				std::shared_ptr<LuaCallbackConnectionCancellationState> connectionCancellationState;
		};
		struct ActiveRawIngressOperation
		{
				QSharedPointer<IncomingPresentationWork>                presentationWork;
				quint64                                                 id{0};
				WorldSocketInputMetadata                                metadata;
				quint64                                                 connectionEpoch{0};
				quint64                                                 continuationTicket{0};
				RawIngressSource                                        source{RawIngressSource::Network};
				bool                                                    processingComplete{false};
				std::coroutine_handle<>                                 rawDataCoroutine;
				std::function<void(bool)>                               mutationCompletion;
				std::shared_ptr<LuaCallbackConnectionCancellationState> connectionCancellationState;
				int                                                     executionDepth{0};
				bool                                                    cancellationRequested{false};
		};
		PluginCallbackLaneQueue                                 m_pluginCallbackDispatchQueue;
		PluginCallbackLaneQueue                                 m_pluginCallbackCausalQueue;
		QVector<PluginCallbackLaneQueue *>                      m_pluginCallbackCausalEnqueueScopes;
		qsizetype                                               m_stagedPluginCallbackCausalCommandCount{0};
		QHash<quint64, LuaBatchDispatchResult>                  m_pluginCallbackDispatchResults;
		QHash<quint64, SuspendedPluginCallbackDispatch>         m_suspendedPluginCallbackDispatches;
		QHash<quint64, PendingPluginCallbackResultContinuation> m_pendingPluginCallbackResultContinuations;
		QQueue<PendingTraceOperation>                           m_pendingTraceOperations;
		QQueue<PendingChatNoteOperation>                        m_pendingChatNoteOperations;
		QQueue<OutgoingPacketDebugRecord>                       m_outgoingPacketDebugRecords;
		std::optional<OutgoingPacketDebugPublication>           m_outgoingPacketDebugPublication;
		std::shared_ptr<PendingPartialLineDispatchState>        m_pendingPartialLineDispatch;
		std::shared_ptr<CausalPluginCallbackSnapshotRevision>   m_causalPluginCallbackSnapshotRevision{
		    std::make_shared<CausalPluginCallbackSnapshotRevision>()};
		QVector<std::shared_ptr<CausalPluginCallbackSnapshotRevision>>
		                                               m_causalPluginCallbackSnapshotCaptureStack;
		QVector<PluginCallbackMutationPlaybackContext> m_pluginCallbackMutationPlaybackContexts;
		QVector<std::shared_ptr<LuaDeferredRuntimeMutationPlayback>>
		    m_activeLuaDeferredRuntimeMutationPlaybackStack;
		QVector<std::shared_ptr<LuaCallbackMutationDependencyState>>
		                                         m_activeLuaCallbackMutationDependencyStack;
		quint64                                  m_nextPluginCallbackDispatchId{1};
		quint64                                  m_nextSuspendedPluginCallbackResumeId{1};
		quint64                                  m_nextPluginCallbackResultContinuationId{1};
		int                                      m_pendingActiveStateTransitionCount{0};
		bool                                     m_lastPendingActiveState{false};
		bool                                     m_pluginCallbackDispatchActive{false};
		bool                                     m_tracePluginCallbackPending{false};
		bool                                     m_pendingTraceDrainQueued{false};
		bool                                     m_drainingPendingTraceOperations{false};
		quint64                                  m_traceStateRevision{0};
		bool                                     m_chatNotePluginCallbackPending{false};
		bool                                     m_drainingPendingChatNoteOperations{false};
		bool                                     m_drainingOutgoingPacketDebugRecords{false};
		bool                                     m_pluginCallbackDispatchWorkerInFlight{false};
		bool                                     m_pluginCallbackStrictOrderingFenceInFlight{false};
		bool                                     m_pluginCallbackDispatchDrainQueued{false};
		bool                                     m_pluginCallbackDispatchShuttingDown{false};
		bool                                     m_runtimeDestructionStarted{false};
		bool                                     m_initialConfigurationPending{false};
		int                                      m_pluginCallbackCompletionDeliveryDepth{0};
		int                                      m_pluginCallbackMutationPlaybackDepth{0};
		int                                      m_windowAddHotspotMutationPlaybackDepth{0};
		int                                      m_windowAddHotspotCallDepth{0};
		QQueue<RawIngressPayload>                m_pendingRawIngressPayloads;
		std::optional<ActiveRawIngressOperation> m_activeRawIngressOperation;
		quint64                                  m_nextRawIngressOperationId{1};
		quint64                                  m_currentRawIngressOperationId{0};
		std::shared_ptr<LuaCallbackConnectionCancellationState> m_currentConnectionCancellationState;
		LuaCallbackIncomingLineObservation                      m_currentIncomingLineLuaObservation;
		bool                                                    m_rawIngressProcessing{false};
		bool                                                    m_drainingPendingRawIngressPayloads{false};
		bool                                                    m_pendingRawIngressPayloadDrainQueued{false};
		int                                                     m_incomingStreamPresentationBatchDepth{0};
		QWeakPointer<IncomingPresentationChunk>                 m_currentIncomingPresentationChunk;
		QQueue<QSharedPointer<IncomingPresentationChunk>>       m_incomingPresentationChunks;
		quint64                                                 m_incomingPresentationReadyRevision{0};
		int                                                     m_pendingMiniWindowMouseX{0};
		int                                                     m_pendingMiniWindowMouseY{0};
		QString                                                 m_pendingMiniWindowMouseWindowName;
		bool                                                    m_hasPendingMiniWindowMouseMoved{false};
		bool                                                    m_pendingMiniWindowMouseMovedQueued{false};
		bool                                        m_pendingMiniWindowMouseMoveBlocksHotspotAdd{false};
		QList<Include>                              m_includes;
		QString                                     m_comments;
		IndexedRingBuffer<LineEntry>                m_lines;
		QHash<qint64, LineEntry>                    m_pendingOutputLogLines;
		bool                                        m_pluginStateFinalizationStarted{false};
		bool                                        m_pluginStateFinalized{false};
		bool                                        m_sessionStateOutputBufferSealed{false};
		QMap<qint64, int>                           m_acceleratorKeyToCommand;
		QMap<int, AcceleratorEntry>                 m_commandToAcceleratorEntry;
		int                                         m_nextAcceleratorCommand{kAcceleratorFirstCommand};
		QMap<QString, MiniWindow>                   m_miniWindows;
		int                                         m_miniWindowMutationBatchDepth{0};
		bool                                        m_miniWindowsChangedPending{false};
		MiniWindowChangeEffects                     m_pendingMiniWindowChangeEffects;
		MiniWindowHotspotInstanceMap                m_pendingMiniWindowAddedHotspots;
		bool                                        m_miniWindowAddedHotspotHoverCheckQueued{false};
		// Preview rendering temporarily mutates an authoritative MiniWindow and then rolls it back. Suppress both
		// stable-snapshot publication and the public change signal while that transaction is in progress.
		bool                                        m_suppressMiniWindowsChangedPublication{false};
		quint64                                     m_miniWindowLayoutMutationRevision{0};
		quint64                                     m_miniWindowLayoutPresentationRevision{0};
		std::optional<MiniWindowLayoutCacheKey>     m_miniWindowLayoutCacheKey;
		int                                         m_outputViewMutationBatchDepth{0};
		int                                         m_outputViewMutationBatchInitialLineCount{0};
		bool                                        m_outputViewLineChangedPending{false};
		int                                         m_outputViewLineChangedIndex{-1};
		bool                                        m_outputViewRangeChangedPending{false};
		int                                         m_outputViewFirstChangedIndex{-1};
		int                                         m_outputViewLastChangedIndexExclusive{-1};
		bool                                        m_outputViewTailAppendPending{false};
		int                                         m_outputViewFirstAppendedIndex{-1};
		int                                         m_outputViewLastAppendedIndexExclusive{-1};
		QVector<OutputBufferEdit>                   m_outputViewStructuralEditsPending;
		std::shared_ptr<WorldOutputRenderModel>     m_outputRenderModel;
		/** Number of passive presentations requiring synchronous render-delta delivery. */
		int                                         m_outputRenderDeltaObserverCount{0};
		mutable quint64                             m_outputPresentationMutationSequence{0};
		QString                                     m_partialOutputPresentationText;
		QVector<StyleSpan>                          m_partialOutputPresentationSpans;
		quint64                                     m_partialOutputPresentationRevision{0};
		int                                         m_absoluteReferenceRightOver{0};
		int                                         m_absoluteReferenceBottomOver{0};
		int                                         m_absoluteReferenceRightUnder{0};
		int                                         m_absoluteReferenceBottomUnder{0};
		double                                      m_absoluteMiniWindowScaleXOver{1.0};
		double                                      m_absoluteMiniWindowScaleYOver{1.0};
		double                                      m_absoluteMiniWindowScaleXUnder{1.0};
		double                                      m_absoluteMiniWindowScaleYUnder{1.0};
		QSet<QString>                               m_specialFontPaths;
		QVector<QString>                            m_specialFontPathOrder;
		QVector<int>                                m_specialFontIds;
		QStringList                                *m_logDiagnostics{nullptr};
		QFile                                       m_logFile;
		QString                                     m_logFileName;
		QString                                     m_logRotationBaseFileName;
		bool                                        m_logRotateInProgress{false};
		QString                                     m_defaultWorldDirectory;
		QString                                     m_defaultLogDirectory;
		QString                                     m_startupDirectory;
		QString                                     m_worldFilePath;
		QString                                     m_pluginsDirectory;
		QString                                     m_stateFilesDirectory;
		QString                                     m_fileBrowsingDirectory;
		QString                                     m_preferencesDatabaseName;
		QString                                     m_translatorFile;
		QString                                     m_locale;
		QString                                     m_fixedPitchFont;
		QString                                     m_statusMessage;
		QString                                     m_wordUnderMenu;
		bool                                        m_wordUnderMenuResolved{false};
		bool                                        m_debugIncomingPackets{false};
		QString                                     m_lastImmediateExpression;
		QString                                     m_lastCommandSent;
		QString                                     m_lastTelnetSubnegotiation;
		int                                         m_totalLinesSent{0};
		QDateTime                                   m_lastUserInput;
		int                                         m_linesReceived{0};
		int                                         m_utf8ErrorCount{0};
		int                                         m_lastLineWithIacGa{0};
		unsigned short                              m_currentActionSource{eUnknownActionSource};
		int                                         m_newLines{0};
		bool                                        m_doingSimulate{false};
		bool                                        m_tabCompleteFunctions{false};
		QSet<QString>                               m_shiftTabCompleteItems;
		bool                                        m_active{false};
		int                                         m_triggersMatchedThisSession{0};
		int                                         m_triggersEvaluatedCount{0};
		int                                         m_aliasesMatchedThisSession{0};
		int                                         m_aliasesEvaluatedCount{0};
		int                                         m_timersFiredThisSession{0};
		int                                         m_connectPhase{eConnectNotConnected};
		bool                                        m_connectViaProxy{false};
		bool                                        m_tlsEncryptionEnabled{false};
		int                                         m_tlsMethod{0};
		bool                                        m_tlsDisableCertificateValidation{false};
		bool                                        m_socketReadyForWorld{false};
		bool                                        m_nawsWindowSizeRefreshQueued{false};
		quint64                                     m_startTlsFallbackGeneration{0};
		QString                                     m_proxyAddressString;
		quint32                                     m_proxyAddressV4{0};
		int                                         m_lastPreferencesPage{0};
		QString                                     m_lastTriggerTreeExpandedGroup;
		QString                                     m_lastAliasTreeExpandedGroup;
		QString                                     m_lastTimerTreeExpandedGroup;
		bool                                        m_hasCachedIp{false};
		QDateTime                                   m_connectTime;
		bool                                        m_disconnectOk{true};
		bool                                        m_reconnectOnLinkFailure{false};
		bool                                        m_incomingSocketDataPaused{false};
		bool                                        m_reloadReattachSuppressConnectActions{false};
		bool                                        m_reloadReattachMccpProbePending{false};
		bool                                        m_reloadReattachMccpResumePending{false};
		bool                                        m_reloadReattachLookProbeSent{false};
		bool                                        m_reloadReattachUseDeferredMxpReplay{false};
		qsizetype                                   m_reloadReattachMccpProbeDecisionOffset{0};
		int                                         m_reloadMccpProbeTimeoutPass{0};
		QByteArray                                  m_reloadReattachMccpProbeBuffer;
		QList<TelnetProcessor::MxpEvent>            m_reloadReattachMxpProbeEvents;
		QList<TelnetProcessor::MxpModeChange>       m_reloadReattachMxpProbeModeChanges;
		QList<TelnetProcessor::TelnetStreamEvent>   m_reloadReattachTelnetStreamEvents;
		bool                                        m_reloadReattachInitialServerSideWrapActive{false};
		quint64                                     m_reloadMccpProbeGeneration{0};
		bool                                        m_reloadMccpDisableForReloadArmed{false};
		bool                                        m_reloadMccpDisableForReloadFatal{false};
		QQueue<QSharedPointer<CausalOutboundGroup>> m_causalOutboundGroups;
		QVector<CausalOutboundScopeSlot>            m_causalOutboundScopeSlots;
		QVector<qsizetype>                          m_freeCausalOutboundScopeSlots;
		QSharedPointer<CausalOutboundGroup>         m_currentCausalOutboundGroup;
		QSharedPointer<CausalOutboundGroup>         m_flushingCausalOutboundGroup;
		CausalOutboundScopeHandle                   m_currentCausalOutboundScope;
		quint64                                     m_connectionEpoch{1};
		std::shared_ptr<LuaCallbackConnectionCancellationState> m_connectionCancellationState{
		    std::make_shared<LuaCallbackConnectionCancellationState>(m_connectionEpoch)};
		std::shared_ptr<LuaCallbackRuntimeLifetimeState> m_pluginCallbackRuntimeLifetimeState{
		    std::make_shared<LuaCallbackRuntimeLifetimeState>()};
		std::shared_ptr<LuaScriptReloadCancellationState> m_luaScriptReloadCancellationState{
		    std::make_shared<LuaScriptReloadCancellationState>()};
		QDateTime                               m_statusTime;
		QDateTime                               m_lastFlushTime;
		QDateTime                               m_clientStartTime;
		QDateTime                               m_worldStartTime;
		int                                     m_mxpErrors{0};
		bool                                    m_mxpActive{false};
		bool                                    m_outputFrozen{false};
		TextRectangleSettings                   m_textRectangle;
		QMap<int, UdpListener>                  m_udpListeners;
		TestSoundBackend                        m_testSoundBackend;
		mutable QMutex                          m_testSoundBackendMutex;
		std::atomic_bool                        m_hasTestSoundBackend{false};
		mutable std::atomic<quint64>            m_testSoundRevision{1};
		mutable std::atomic_bool                m_testLuaAudioInitialized{true};
		QPointer<SoundEngine>                   m_soundEngine;
		QMudAtomicSharedPtr<SoundEngineSession> m_soundSession{std::shared_ptr<SoundEngineSession>{}};
		std::atomic<quint64>                    m_nextTestSoundPreparationToken{1};
		QString                                 m_mspDefaultSoundUrl;
		QString                                 m_mxpDefaultSoundUrl;
		int                                     m_outputFontHeight{0};
		int                                     m_outputFontWidth{0};
		int                                     m_inputFontHeight{0};
		int                                     m_inputFontWidth{0};
		int                                     m_queuedCommandCount{0};
		bool                                    m_removeMapReverses{true};
		qint64                                  m_bytesIn{0};
		qint64                                  m_bytesOut{0};
		int                                     m_inputPacketCount{0};
		int                                     m_outputPacketCount{0};
		bool                                    m_isMapping{false};
		bool                                    m_variablesChanged{false};
		bool                                    m_lineOmittedFromOutput{false};
		bool                                    m_traceEnabled{false};
		bool                                    m_worldFileModified{false};
		qint64                                  m_newlinesReceived{0};
		bool                                    m_scriptFileChanged{false};
		bool                                    m_loadingDocument{false};
		int                                     m_drawOutputWindowCallbackInFlightDepth{0};
		int                                     m_screendrawMutationReplayDepth{0};
		int                                     m_drawOutputWindowMutationReplayDepth{0};
		int                                     m_suppressWorldOutputResizedCallbacks{0};
		bool                                    m_pluginInstallDeferred{false};
		bool                                    m_pluginInstallInProgress{false};
		bool                                    m_pluginInstallRetryQueued{false};
		QVector<std::function<void()>>          m_pluginInstallCommittedWaiters;
		bool                                    m_deferredConnectAfterPluginInstallPending{false};
		bool                                    m_deferredWorldConnectHandlersPending{false};
		QString                                 m_deferredConnectHost;
		quint16                                 m_deferredConnectPort{0};
		int                                     m_outputWindowRedrawCount{0};
		QFileSystemWatcher                     *m_scriptWatcher{nullptr};
		mutable QString                         m_cachedScriptFileModTimePath;
		mutable QDateTime                       m_cachedScriptFileModTime;
		mutable bool                            m_cachedScriptFileModTimeInitialized{false};
		mutable bool                            m_cachedScriptFileExists{false};
		QVector<MxpTagFrame>                    m_mxpTagStack;
		QVector<MxpOpenTag>                     m_mxpOpenTags;
		QByteArray                              m_mxpTextBuffer;
		QString                                 m_windowTitleOverride;
		QString                                 m_mainTitleOverride;
		class LuaCallbackEngine                *m_luaCallbacks{nullptr};
		/**
		 * Owns asynchronous mutation-delivery recovery as well as the Lua worker lanes. Its recovery
		 * consumer re-enters this WorldRuntime, so the destructor must reset it explicitly before
		 * destroying callback engines or any runtime cache/state; declaration order is not sufficient.
		 */
		std::unique_ptr<ILuaExecutor>           m_luaExecutor;
		std::shared_ptr<QMudGmcp::Publication>  m_gmcpPublication;
		bool                                    m_reloadPreparing{false};
		QMudGmcp::History                       m_gmcpHistory;
		QTimer                                 *m_gmcpHistoryTimer{nullptr};
		/**
		 * @brief Evicts history older than one hour, protecting the latest five records.
		 * @param now Timestamp of this periodic check.
		 */
		void                                    evictGmcpHistory(const QDateTime &now);
		QMap<QString, QMap<QString, int>>       m_gmcpModules;
		QMap<QString, quint64>                  m_gmcpModuleOwners;
		QString                                 m_luaScriptText;
		WorldCommandProcessor                  *m_commandProcessor{nullptr};
		bool                                    m_initialStartPausedStateApplied{false};
		QList<QString>                          m_mappingList;
		qint64                                  m_triggerTimeNs{0};
		qint64                                  m_aliasTimeNs{0};
		QElapsedTimer                           m_lineTimer;
		qint64                                  m_nextLineNumber{1};
		int                                     m_outputLineNumberDiscontinuityCount{0};
		enum class LuaContextLineState : quint8
		{
			Inactive,
			Pending,
			Buffered,
			AwaitingReplacement,
			Removed,
			Committed
		};
		struct IncomingLineLuaContextState
		{
				LuaContextLineState state{LuaContextLineState::Inactive};
				int                 bufferIndex{0};
				qint64              lineNumber{0};
				LineEntry           pendingEntry;
		};
		LuaContextLineState m_luaContextLineState{LuaContextLineState::Inactive};
		int                 m_luaContextLineBufferIndex{0};
		qint64              m_luaContextLineNumber{0};
		LineEntry           m_luaPendingContextLineEntry;
		int                 m_deferredHiddenLuaContextLineBufferIndex{0};
		qint64              m_deferredHiddenLuaContextLineNumber{0};
		QHash<LuaCallbackOutputCursorKey, LuaCallbackOutputInsertionCursor>
		                                            m_luaCallbackAfterAnchorInsertionCursors;
		QHash<qint64, QSet<quint64>>                m_luaCallbackOutputStreamsByAnchorLineNumber;
		QHash<quint64, QSet<qint64>>                m_luaCallbackOutputAnchorLinesByStream;
		qint64                                      m_luaCallbackOutputIndexOrigin{0};
		const std::shared_ptr<std::atomic<quint64>> m_luaCallbackOutputHeadRemovalCount =
		    std::make_shared<std::atomic<quint64>>(0);
		mutable quint64 m_luaCallbackLineBufferSnapshotGeneration{0};
		mutable quint64 m_luaCallbackCurrentLineSnapshotGeneration{0};
		mutable quint64 m_luaCallbackLastLineBufferSnapshotCacheGeneration{0};
		mutable QSharedPointer<const LuaCallbackLineBufferSnapshot> m_luaCallbackLastLineBufferSnapshotCache;
		mutable quint64 m_luaCallbackLineBufferSnapshotCacheGeneration{0};
		mutable QSharedPointer<const LuaCallbackLineBufferSnapshot> m_luaCallbackLineBufferSnapshotCache;
		mutable quint64 m_luaCallbackRecentLineBufferSnapshotCacheGeneration{0};
		mutable QSharedPointer<const LuaCallbackLineBufferSnapshot>
		                m_luaCallbackRecentLineBufferSnapshotCache;
		mutable quint64 m_luaCallbackRecentTextLineBufferSnapshotCacheGeneration{0};
		mutable QSharedPointer<const LuaCallbackLineBufferSnapshot>
		                m_luaCallbackRecentTextLineBufferSnapshotCache;
		mutable quint64 m_luaCallbackDispatchSnapshotGeneration{0};
		mutable quint64 m_luaCallbackDispatchSnapshotCacheGeneration{0};
		/** Number of complete dispatch snapshots requested; used to lock boundary recapture behavior. */
		mutable quint64 m_luaCallbackDispatchSnapshotCaptureCount{0};
		mutable quint64 m_luaCallbackDispatchSnapshotBaseBuildCount{0};
		mutable quint64 m_luaCallbackDispatchSnapshotBasePatchCount{0};
		mutable std::array<quint64, static_cast<size_t>(LuaCallbackStableSnapshotDomain::Count)>
		                m_luaCallbackStableSnapshotDomainPopulationCounts{};
		mutable int     m_luaCallbackSnapshotMutationBatchDepth{0};
		mutable quint32 m_pendingLuaCallbackStableSnapshotPatchMask{0};
		mutable QHash<LuaCallbackStableSnapshotDomain, PendingLuaCallbackStableSnapshotPatches>
		                                                  m_pendingLuaCallbackScopedSnapshotPatchIdsByDomain;
		/**
		 * Runtime-owned mutable stable base. Workers never receive this object: capture always makes a
		 * top-level copy first. Patching a Qt implicitly-shared member detaches that member, so snapshots
		 * already running on the callback lane retain their immutable pre-patch data.
		 */
		mutable QSharedPointer<LuaCallbackSnapshot>       m_luaCallbackDispatchSnapshotBaseCache;
		mutable QSharedPointer<const LuaCallbackSnapshot> m_luaCallbackTurnChatSnapshotCache;

		mutable bool m_luaCallbackTurnChatSnapshotInvalidationQueued{false};
		mutable QSharedPointer<const LuaCallbackCommandUiPresentationSnapshot>
		    m_luaCallbackCommandUiPresentationSnapshot;
		mutable QSharedPointer<const LuaCallbackMainWindowPresentationSnapshot>
		    m_luaCallbackCommandUiMainWindowPresentation;
		mutable QSharedPointer<const LuaCallbackSoundPresentationSnapshot>
		                                 m_luaCallbackSoundPresentationSnapshot;
		mutable bool                     m_luaCallbackCommandUiPresentationDirty{true};
		mutable bool                     m_luaCallbackSoundPresentationDirty{true};
		QVector<QMetaObject::Connection> m_luaCallbackViewPresentationConnections;
		QMetaObject::Connection          m_luaCallbackCommandQueueConnection;
		quint64                          m_luaCallbackMiniWindowStableRevision{1};
		LuaCallbackPersistentSlotMap<LuaCallbackMiniWindowsSnapshotState::PresentationSnapshot>
		                           m_luaCallbackMiniWindowPresentationByRuntimeId;
		QHash<QString, quint64>    m_luaCallbackMiniWindowPresentationRuntimeIdByName;
		QHash<QByteArray, quint32> m_luaCallbackEntitySlotsByName;
		mutable QSharedPointer<const QHash<QByteArray, quint32>> m_luaCallbackPublishedEntitySlotsByName;
		mutable LuaCallbackPersistentSlotMap<LuaCallbackEntitySnapshotRow> m_luaCallbackEntityValuesBySlot;
		mutable QHash<quint32, LuaCallbackEntitySnapshotRow>  m_pendingLuaCallbackEntityRowsBySlot;
		quint32                                               m_nextLuaCallbackEntitySlot{1};
		mutable bool                                          m_luaCallbackEntityNameIndexDirty{false};
		QMap<QByteArray, LuaCallbackCustomElementSnapshotRow> m_luaCallbackCustomElements;
		quint64                                               m_nextLuaCallbackCustomElementRevision{1};
};

/**
 * @brief Lossless rule conversion shared by stable-base population and callback-local overlays.
 *
 * Keeping one conversion path is required: nested `CallPlugin` snapshots must serialize callback-local rule
 * mutations with exactly the same fields used by cold construction and runtime-side stable patches.
 */
namespace QMudLuaCallbackRuleSnapshot
{
	[[nodiscard]] QList<LuaCallbackTriggerSnapshot>
	                                              fromTriggers(const QList<WorldRuntime::Trigger> &triggers);
	[[nodiscard]] LuaCallbackAliasSnapshot        fromAlias(const WorldRuntime::Alias &alias);
	[[nodiscard]] QList<LuaCallbackAliasSnapshot> fromAliases(const QList<WorldRuntime::Alias> &aliases);
	[[nodiscard]] QList<LuaCallbackTimerSnapshot> fromTimers(const QList<WorldRuntime::Timer> &timers);
} // namespace QMudLuaCallbackRuleSnapshot

namespace QMudLuaCallbackLineSnapshot
{
	/**
	 * @brief Converts one runtime style span to its lossless callback transport form.
	 */
	[[nodiscard]] LuaCallbackLineStyleSnapshot fromStyleSpan(const WorldRuntime::StyleSpan &span);
	/**
	 * @brief Restores one runtime style span from its callback transport form.
	 */
	[[nodiscard]] WorldRuntime::StyleSpan      toStyleSpan(const LuaCallbackLineStyleSnapshot &snapshot);
	/**
	 * @brief Converts one runtime line entry to its lossless callback transport form.
	 */
	[[nodiscard]] LuaCallbackLineEntrySnapshot fromLineEntry(const WorldRuntime::LineEntry &entry);
	/**
	 * @brief Restores one runtime line entry from its callback transport form.
	 */
	[[nodiscard]] WorldRuntime::LineEntry      toLineEntry(const LuaCallbackLineEntrySnapshot &snapshot);
} // namespace QMudLuaCallbackLineSnapshot

#endif // QMUD_WORLDRUNTIME_H

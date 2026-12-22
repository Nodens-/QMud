/*
 * QMud Project
 * Copyright (c) 2026 Panagiotis Kalogiratos (Nodens)
 *
 * File: AppController.h
 * Role: Application-level command routing interfaces that bridge menus/actions to world, dialog, and runtime
 * operations.
 */

#ifndef QMUD_APPCONTROLLER_H
#define QMUD_APPCONTROLLER_H

#include "WorldViewGlobalSettings.h"
#include "XmlImportResult.h"

#include "ColorPacking.h"
// ReSharper disable once CppUnusedIncludeDirective
#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QMap>
#include <QMutex>
#include <QObject>
#include <QPageLayout>
#include <QPointer>
#include <QRandomGenerator>
#include <QScopedPointer>
#include <QSet>
#include <QSplashScreen>
#include <QString>
#include <QStringList>
#include <QTranslator>
#include <QVariant>
// ReSharper disable once CppUnusedIncludeDirective
#include <QVector>
#include <QWaitCondition>
#include <QtSql/QSqlDatabase>
#include <atomic>
#include <functional>
#include <memory>

class MainWindow;
class ActivityDocument;
class WorldChildWindow;
class WorldDocument;
class WorldRuntime;
class WorldView;
class WorldPreferencesDialog;
class SoundEngine;
class QMdiSubWindow;
class NameGenerator;
class QDialog;
class QEvent;
class QNetworkAccessManager;
class QThread;
class QTimer;
class QWidget;
namespace QMudPreferences
{
	template <typename T> class Operation;
}

class AppControllerTestAccess;
class tst_AppControllerFileOpen;
class tst_WorldObserverLifecycle;
struct ReloadWorldState;
struct lua_State;

/**
 * @brief Application-level orchestrator for windows, commands, and persistence.
 *
 * Coordinates world lifecycle, menu command dispatch, settings migration, and
 * cross-component operations spanning runtimes and top-level UI.
 */
class AppController : public QObject
{
		Q_OBJECT
		friend class AppControllerTestAccess;
		friend class tst_AppControllerFileOpen;
		friend class tst_WorldObserverLifecycle;

	public:
		/**
		 * @brief Direction alias tuple used for logging, sending, and reverse lookup.
		 */
		struct MapDirection
		{
				QString toLog;
				QString toSend;
				QString reverse;
		};

		/**
		 * @brief Returns singleton app-controller instance.
		 * @return Singleton app-controller pointer.
		 */
		static AppController *instance();
		/**
		 * @brief Resolves bundled help database path.
		 * @return Help database file path.
		 */
		static QString        resolveHelpDatabasePath();
		/**
		 * @brief Destroys app controller and owned resources.
		 */
		~AppController() override;

		enum NewDocumentType
		{
			eNormalNewDocument,
			eQuickConnect,
			eTelnetFromBrowser
		};

		/**
		 * @brief Creates application controller.
		 * @param disableAutoConnectForExecution Whether preference-driven automatic connections are disabled for
		 * this process execution.
		 * @param parent Optional Qt parent object.
		 */
		explicit AppController(bool disableAutoConnectForExecution = false, QObject *parent = nullptr);

		/**
		 * @brief Starts initialization path with splash-screen flow.
		 */
		void                         startWithSplash();
		/**
		 * @brief Binds top-level main window.
		 * @param window Main window pointer.
		 */
		void                         setMainWindow(MainWindow *window);
		/**
		 * @brief Returns bound main window.
		 * @return Bound main window pointer, or `nullptr`.
		 */
		[[nodiscard]] MainWindow    *mainWindow() const;
		/**
		 * @brief Performs startup initialization sequence.
		 * @return `true` when initialization succeeds.
		 */
		bool                         initialize();
		/**
		 * @brief Applies global preferences to runtime UI/components.
		 */
		void                         applyGlobalPreferences();
		/**
		 * @brief Reloads Lua-visible globals after preference changes.
		 */
		void                         reloadGlobalPreferencesForLua();
		/**
		 * @brief Triggers immediate manual check for application updates.
		 * @param uiParent Preferred parent for any immediate update-check UI.
		 */
		void                         checkForUpdatesNow(QWidget *uiParent = nullptr);
		/**
		 * @brief Returns whether the update-check/update-install mechanism is available.
		 * @return `true` when update checks are enabled for this runtime.
		 */
		[[nodiscard]] static bool    isUpdateMechanismAvailable();
		/**
		 * @brief Returns a user-facing reason when update mechanism is unavailable.
		 * @return Empty when updates are available, otherwise unavailable reason.
		 */
		[[nodiscard]] static QString updateMechanismUnavailableReason();
		/**
		 * @brief Queues or dispatches one operating-system file-association request.
		 * @param path Exact native file path supplied by the operating system.
		 * @param suppressAutoConnect Suppress preference-driven automatic connection for this open request.
		 * @return `true` when the request was queued or opened successfully.
		 */
		bool        handleFileAssociationRequest(const QString &path, bool suppressAutoConnect = false);
		/**
		 * @brief Captures application-level file-open requests until startup is ready to open documents.
		 * @param watched Object receiving the event.
		 * @param event Event being delivered.
		 * @return `true` when a local file-open request was consumed, including a rejected unsafe request.
		 */
		bool        eventFilter(QObject *watched, QEvent *event) override;
		/**
		 * @brief Registers OS-level file associations.
		 * @param errorMessage Optional output error message.
		 * @return `true` on successful registration.
		 */
		static bool registerFileAssociations(QString *errorMessage = nullptr);
		/**
		 * @brief Saves main window placement settings.
		 */
		void        saveWindowPlacement() const;
		/**
		 * @brief Saves view-related preference values.
		 */
		void        saveViewPreferences();
		/**
		 * @brief Saves session-state data for reopen flows.
		 */
		void        saveSessionState() const;
		/**
		 * @brief Persists open-world autosave and session state before normal shutdown.
		 *
		 * This helper does not close windows; it only writes state that must survive even if a
		 * later connected-world close confirmation cancels shutdown.
		 *
		 * @param errorMessage Optional output error text when persistence fails.
		 * @return `true` when all open-world shutdown state was saved successfully.
		 */
		[[nodiscard]] bool saveOpenWorldStateBeforeShutdown(QString *errorMessage = nullptr) const;
		/**
		 * @brief Sets activity document model instance.
		 * @param doc Activity document pointer.
		 */
		void               setActivityDocument(ActivityDocument *doc);
		/**
		 * @brief Returns current activity document model.
		 * @return Activity document pointer, or `nullptr`.
		 */
		[[nodiscard]] ActivityDocument *activityDocument() const;
		/**
		 * @brief Opens a world or text file without changing the recent-file list.
		 * @param path Document path.
		 * @return `true` when document opens successfully.
		 */
		bool                            openDocumentFile(const QString &path);
		/**
		 * @brief Opens a world or text file selected by a direct user action and records it as recent.
		 * @param path Document path selected by the user.
		 * @return `true` when the document opens successfully.
		 */
		bool                            openDocumentFileFromUserAction(const QString &path);
		/**
		 * @brief Opens a plain text document in notepad/text view.
		 * @param path Text document path.
		 * @param relatedRuntime Optional world runtime associated with the text document.
		 * @return `true` on successful open.
		 */
		[[nodiscard]] bool              openTextDocument(const QString &path,
		                                                 WorldRuntime  *relatedRuntime = nullptr) const;
		/**
		 * @brief Opens multiple worlds from a persisted list without changing the recent-file list.
		 * @param items World file list.
		 * @param activateFirstOnly Activate only the first opened world when `true`.
		 */
		void                            openWorldsFromList(const QStringList &items, bool activateFirstOnly);
		/**
		 * @brief Restores child window geometry for one world.
		 * @param worldName World name key.
		 * @param window Target subwindow.
		 */
		void restoreWorldWindowPlacement(const QString &worldName, QMdiSubWindow *window) const;
		/**
		 * @brief Saves child window geometry for one world.
		 * @param worldName World name key.
		 * @param window Source subwindow.
		 */
		void saveWorldWindowPlacement(const QString &worldName, const QMdiSubWindow *window) const;
		/**
		 * @brief Changes process cwd to file-browsing directory.
		 */
		void changeToFileBrowsingDirectory() const;
		/**
		 * @brief Changes process cwd to startup directory.
		 */
		void changeToStartupDirectory() const;
		/**
		 * @brief Returns default world-files directory path.
		 * @return Default world directory path.
		 */
		[[nodiscard]] QString                        defaultWorldDirectory() const;
		/**
		 * @brief Returns ini/preferences file path.
		 * @return INI/preferences database path.
		 */
		[[nodiscard]] QString                        iniFilePath() const;
		/**
		 * @brief Reads one global option value.
		 * @param name Global option key.
		 * @return Option value.
		 */
		[[nodiscard]] QVariant                       getGlobalOption(const QString &name) const;
		/**
		 * @brief Returns the shared typed settings used by every world view.
		 * @return Application-wide world-view settings.
		 */
		[[nodiscard]] const WorldViewGlobalSettings &worldViewGlobalSettings() const noexcept;
		/**
		 * @brief Returns list of known global option names.
		 * @return Global option key list.
		 */
		static QStringList                           globalOptionList();
		/**
		 * @brief Writes integer global option.
		 * @param name Option key.
		 * @param value Integer value.
		 */
		void                                         setGlobalOptionInt(const QString &name, int value);
		/**
		 * @brief Writes string global option.
		 * @param name Option key.
		 * @param value String value.
		 */
		void                               setGlobalOptionString(const QString &name, const QString &value);
		/**
		 * @brief Returns xterm palette color at index.
		 * @param index Palette index.
		 * @return Packed xterm color value.
		 */
		[[nodiscard]] QMudColorRef         xtermColorAt(int index) const;
		/**
		 * @brief Selects xterm color cube preset.
		 * @param which Preset selector.
		 */
		void                               setXtermColourCube(int which);
		/**
		 * @brief Returns mutable name generator instance.
		 * @return Mutable name generator pointer.
		 */
		NameGenerator                     *nameGenerator();
		/**
		 * @brief Returns const name generator instance.
		 * @return Const name generator pointer.
		 */
		[[nodiscard]] const NameGenerator *nameGenerator() const;
		/**
		 * @brief Maps movement direction to configured log text.
		 * @param direction Direction token.
		 * @return Mapped log text.
		 */
		[[nodiscard]] QString              mapDirectionToLog(const QString &direction) const;
		/**
		 * @brief Maps movement direction to configured send text.
		 * @param direction Direction token.
		 * @return Mapped send text.
		 */
		[[nodiscard]] QString              mapDirectionToSend(const QString &direction) const;
		/**
		 * @brief Returns reverse mapping for a movement direction.
		 * @param direction Direction token.
		 * @return Reverse direction token/text.
		 */
		[[nodiscard]] QString              mapDirectionReverse(const QString &direction) const;
		/**
		 * @brief Returns a snapshot of configured movement directions.
		 * @return Direction mapping keyed by normalized direction token.
		 */
		[[nodiscard]] QHash<QString, MapDirection> mapDirectionSnapshot() const;
		/**
		 * @brief Resolves potentially relative path to absolute path.
		 * @param fileName Relative or absolute path.
		 * @return Absolute path.
		 */
		[[nodiscard]] QString                      makeAbsolutePath(const QString &fileName) const;
		/**
		 * @brief Returns absolute paths for currently open world log files.
		 * @return Absolute open log file paths for active worlds.
		 */
		[[nodiscard]] QStringList                  activeOpenWorldLogFiles() const;
		/**
		 * @brief Loads one configured-default or persisted-world collection without applying it.
		 * @param runtime Runtime providing persistence paths and include context.
		 * @param optionName Canonical collection override option name.
		 * @param useDefault Load the configured default when `true`, or the saved world collection otherwise.
		 * @param document Receives the loaded collection document.
		 * @param error Optional output error message.
		 * @return `true` when the requested collection loaded successfully.
		 */
		bool loadWorldDefaultCollection(const WorldRuntime *runtime, const QString &optionName,
		                                bool useDefault, std::unique_ptr<WorldDocument> &document,
		                                QString *error = nullptr) const;
		/**
		 * @brief Loads and applies configured or persisted world collections.
		 * @param runtime Runtime instance to update.
		 * @param optionFilter Default-option names to apply atomically; empty independently applies every enabled
		 * default so one invalid file cannot block the others.
		 * @param optionValues Candidate override values used instead of the runtime attributes.
		 * @param error Optional output error message.
		 * @return `true` when every selected collection loaded and was applied.
		 */
		bool applyConfiguredWorldDefaults(WorldRuntime *runtime, const QSet<QString> &optionFilter = {},
		                                  const QMap<QString, QString> &optionValues = {},
		                                  QString                      *error        = nullptr) const;
		/**
		 * @brief Saves dirty world data before a runtime default override replaces a collection.
		 * @param runtime Runtime whose current persistent state must be saved.
		 * @param parent Parent for a required Save World dialog.
		 * @param error Optional output error message; remains empty when Save World is canceled.
		 * @return Operation yielding true when no save was needed or the save completed.
		 */
		QMudPreferences::Operation<bool> saveWorldBeforeDefaultOverride(WorldRuntime           *runtime,
		                                                                WorldPreferencesDialog *parent,
		                                                                QString *error = nullptr);
		/**
		 * @brief Returns next monotonically increasing unique number.
		 * @return Unique number value.
		 */
		qint64                           nextUniqueNumber();
		/**
		 * @brief Seeds shared random generator.
		 * @param seed Seed value.
		 */
		void                             seedRandom(quint32 seed);
		/**
		 * @brief Seeds random generator from seed array.
		 * @param values Seed values.
		 */
		void                             seedRandomFromArray(const QVector<quint32> &values);
		/**
		 * @brief Returns random value in [0,1).
		 * @return Random unit value.
		 */
		double                           nextRandomUnit();
		/**
		 * @brief Creates activity document if not already present.
		 */
		void                             ensureActivityDocument();
		/**
		 * @brief Reacts to world script-file change notification.
		 * @param runtime Runtime that reported script file change.
		 */
		void                             processScriptFileChange(WorldRuntime *runtime);
		/**
		 * @brief Result summary returned by XML import operations.
		 */
		using ImportResult = XmlImportResult;

		/**
		 * @brief Result payload for command-line spell-check replacement decisions.
		 */
		struct SpellCommandResult
		{
				/**
				 * @brief Result status: `-1` unavailable/error, `0` unchanged, `1` replacement available.
				 */
				int     status{-1};
				/**
				 * @brief Replacement text when `status` is `1`.
				 */
				QString replacement;
		};

		/**
		 * @brief Imports selected XML file into current world.
		 * @param path XML file path.
		 * @param mask Import mask.
		 * @return Import result payload.
		 */
		ImportResult importXmlFromFile(const QString &path, unsigned long mask);
		/**
		 * @brief Imports XML text payload into current world.
		 * @param xml XML payload text.
		 * @param mask Import mask.
		 * @return Import result payload.
		 */
		ImportResult importXmlFromText(const QString &xml, unsigned long mask);
		/**
		 * @brief Imports XML text into a specific world runtime.
		 * @param runtime Destination world runtime.
		 * @param xml XML payload text.
		 * @param mask Import mask.
		 * @return Import result payload.
		 */
		ImportResult importXmlFromText(WorldRuntime *runtime, const QString &xml, unsigned long mask);
		/**
		 * @brief Returns true when spell-check subsystem is available.
		 * @return `true` when spell checker is available.
		 */
		bool         isSpellCheckerAvailable();
#ifdef QMUD_ENABLE_LUA_SCRIPTING
		/**
		 * @brief Loads spell-check Lua subsystem if needed.
		 * @return `true` when spell checker is loaded/available.
		 */
		bool               ensureSpellCheckerLoaded();
		/**
		 * @brief Adds or updates a spell-check dictionary entry for a world.
		 * @param worldOwner World owning the spell-check operation.
		 * @param original Original word bytes.
		 * @param action Dictionary action bytes.
		 * @param replacement Replacement word bytes.
		 * @return Scripting API status code.
		 */
		int                addSpellCheckWord(const WorldRuntime *worldOwner, const QByteArray &original,
		                                     const QByteArray &action, const QByteArray &replacement);
		/**
		 * @brief Runs the spell-check string helper for a world.
		 * @param worldOwner World owning the spell-check operation.
		 * @param text Text to check.
		 * @param errorContext User-facing error context.
		 * @return Invalid variant on unavailable/error, otherwise number, string, or string-list result.
		 */
		QVariant           spellCheckString(const WorldRuntime *worldOwner, const QString &text,
		                                    const QString &errorContext);
		/**
		 * @brief Runs the command-line spell-check replacement decision helper.
		 * @param worldOwner World owning the spell-check operation, or `nullptr` for application text.
		 * @param selectedText Text selected for replacement.
		 * @param all Whether the whole input was selected.
		 * @param errorContext User-facing error context.
		 * @return Spell-check command decision result.
		 */
		SpellCommandResult spellCheckCommandText(const WorldRuntime *worldOwner, const QString &selectedText,
		                                         bool all, const QString &errorContext);
		/**
		 * @brief Runs the interactive spell-check dialog helper.
		 * @param worldOwner World owning the spell-check operation.
		 * @param text Text to check.
		 * @param errorContext User-facing error context.
		 * @return Spell-check dialog result.
		 */
		SpellCommandResult spellCheckDialogText(const WorldRuntime *worldOwner, const QString &text,
		                                        const QString &errorContext);
		/**
		 * @brief Releases every spell-check execution state belonging to a closing world.
		 * @param worldOwner World whose spell-check states must be released.
		 */
		void               releaseSpellCheckerForWorld(const WorldRuntime *worldOwner);
		/**
		 * @brief Closes and resets spell-check Lua subsystem.
		 */
		void               closeSpellChecker();
#endif
		/**
		 * @brief Runs the localization debug hook through the owned translator Lua state.
		 * @param message Debug message payload.
		 * @return Legacy TranslateDebug status code.
		 */
		int                translateDebugMessage(const QString &message) const;
		/**
		 * @brief Returns whether the translator Lua state is loaded.
		 * @return `true` when Lua translation support is active.
		 */
		[[nodiscard]] bool isTranslatorLuaAvailable() const;
		/**
		 * @brief Synchronizes macOS bundle payload trees from an app executable directory into a startup
		 * directory.
		 * @param appDirPath Bundle `Contents/MacOS` directory path.
		 * @param binaryName Main executable filename to skip during legacy fallback sync.
		 * @param startupDir Target user startup directory path.
		 */
		static void syncMacBundlePayloadFromAppDir(const QString &appDirPath, const QString &binaryName,
		                                           const QString &startupDir);

	public slots:
		/**
		 * @brief Dispatches top-level command trigger by command name.
		 * @param cmdName Command identifier/name.
		 */
		void onCommandTriggered(const QString &cmdName);

	signals:
		/**
		 * @brief Emitted after the shared world-view settings change.
		 */
		void worldViewGlobalSettingsChanged();

	private:
		/** @brief Controls whether a successful document open changes the recent-file list. */
		enum class RecentFileUpdate
		{
			Preserve,
			Record
		};
		/** @brief Controls preference-driven automatic connection for one document open. */
		enum class InitialAutoConnectPolicy
		{
			AllowIfEnabled,
			Suppress
		};
		/** @brief One queued operating-system file request and its per-open connection policy. */
		struct PendingFileAssociationRequest
		{
				QString path; ///< Exact native file path supplied by the operating system.
				bool    suppressAutoConnect{false}; ///< Whether this open must skip automatic connection.
		};

		/**
		 * @brief Refreshes the typed shared world-view settings from the global preference store.
		 */
		void refreshWorldViewGlobalSettings();
#ifdef QMUD_ENABLE_LUA_SCRIPTING
		enum class InteractiveSpellCheckMode
		{
			Command,
			Dialog
		};

		struct SpellCheckerStateLease
		{
				lua_State          *state{nullptr};
				const WorldRuntime *worldOwner{nullptr};
				QThread            *ownerThread{nullptr};
				quint64             generation{0};
		};

		/**
		 * @brief Runs the common interactive spell-check implementation with API-specific call semantics.
		 * @param worldOwner World owning the spell-check operation, or `nullptr` for application text.
		 * @param text Text to check.
		 * @param all Whether the command API selected the whole input.
		 * @param errorContext User-facing error context.
		 * @param mode Calling API semantics.
		 * @return Interactive spell-check result.
		 */
		SpellCommandResult     spellCheckInteractiveText(const WorldRuntime *worldOwner, const QString &text,
		                                                 bool all, const QString &errorContext,
		                                                 InteractiveSpellCheckMode mode);
		/**
		 * @brief Acquires an independently usable spell-check Lua state for a world and calling thread.
		 * @param worldOwner World owning the state, or `nullptr` for a transient application operation.
		 * @return State lease, or an empty lease when spell checking is unavailable.
		 */
		SpellCheckerStateLease acquireSpellCheckerState(const WorldRuntime *worldOwner);
		/**
		 * @brief Returns or discards a spell-check Lua state lease.
		 * @param lease Lease to release.
		 * @param reusable Whether the state remains valid for reuse.
		 */
		void                   releaseSpellCheckerState(const SpellCheckerStateLease &lease, bool reusable);
		/**
		 * @brief Creates and initializes one spell-check Lua state for the calling thread.
		 * @return Initialized state, or `nullptr` on failure.
		 */
		lua_State             *createSpellCheckerState() const;
		/**
		 * @brief Closes idle spell-check states owned by a terminating thread.
		 * @param ownerThread Thread whose states must be closed.
		 */
		void                   discardSpellCheckerStatesForThread(QThread *ownerThread);
		/**
		 * @brief Closes obsolete idle states on their owning thread.
		 * @param ownerThread Thread whose obsolete states must be closed.
		 */
		void                   discardStaleSpellCheckerStatesForThread(const QThread *ownerThread);
#endif
		/**
		 * @brief Applies an already parsed XML import to the active world.
		 * @param world Active world child window.
		 * @param runtime Active world runtime.
		 * @param document Parsed XML document.
		 * @param mask Import mask.
		 * @return Import result payload.
		 */
		ImportResult          applyImportedDocument(WorldChildWindow *world, WorldRuntime *runtime,
		                                            const WorldDocument &document, unsigned long mask);
		static AppController *s_instance;
		/**
		 * @brief Database and preference loading helpers.
		 * @return `true` when database opens successfully.
		 */
		bool                  openPreferencesDatabase();
		/**
		 * @brief Creates/updates preferences schema and seed rows.
		 * @return Number of schema/population changes applied.
		 */
		[[nodiscard]] int     populateDatabase() const;
		/**
		 * @brief Loads global settings from preferences database.
		 */
		void                  loadGlobalsFromDatabase();
		/**
		 * @brief Returns count of pending DB changes.
		 * @return Number of pending DB changes.
		 */
		[[nodiscard]] int     dbChanges() const;
		/**
		 * @brief Initializes translation/localization subsystem.
		 * @return `true` when i18n setup succeeds.
		 */
		bool                  setupI18N();
		/**
		 * @brief Loads compass/map direction aliases.
		 */
		void                  loadMapDirections();
		/**
		 * @brief Finds configured map direction entry.
		 * @param direction Direction token.
		 * @return Matching map-direction entry, or `nullptr`.
		 */
		[[nodiscard]] const MapDirection *findMapDirection(const QString &direction) const;
		/**
		 * @brief Fills xterm-256 color table.
		 */
		void                              generate256Colours();
		/**
		 * @brief Startup/setup preference application helpers.
		 */
		void                              setupStartupBehavior();
		/**
		 * @brief Applies persisted main-window preferences.
		 */
		void                              applyWindowPreferences();
		/**
		 * @brief Applies update-check/reload-gating preferences.
		 */
		void                              applyUpdatePreferences();
		/**
		 * @brief Applies persisted view preferences.
		 */
		void                              applyViewPreferences() const;
		/**
		 * @brief Restores toolbar layout from persisted state.
		 */
		void                              loadToolbarLayout() const;
		/**
		 * @brief Restores top-level window placement.
		 */
		void                              restoreWindowPlacement();
		/**
		 * @brief Builds recent-files action list.
		 */
		void                              setupRecentFiles() const;
		/**
		 * @brief Loads print setup preferences from storage.
		 */
		void                              loadPrintSetupPreferences();
		/**
		 * @brief Saves print setup preferences to storage.
		 */
		void                              savePrintSetupPreferences() const;
		/**
		 * @brief Applies global connection preferences.
		 */
		void                              applyConnectionPreferences() const;
		/**
		 * @brief Applies global spell-check preferences.
		 */
		void                              applySpellCheckPreferences();
		/**
		 * @brief Applies plugin-related preferences.
		 */
		void                              applyPluginPreferences();
		/**
		 * @brief Applies global font preferences.
		 */
		void                              applyFontPreferences() const;
		/**
		 * @brief Applies child-window behavior preferences.
		 */
		void                              applyChildWindowPreferences() const;
		/**
		 * @brief Applies timer engine preferences.
		 */
		void                              applyTimerPreferences() const;
		/**
		 * @brief Applies word-delimiter preferences.
		 */
		void                              applyWordDelimiterPreferences();
		/**
		 * @brief Applies editor behavior preferences.
		 */
		void                              applyEditorPreferences() const;
		/**
		 * @brief Applies default directories/preferences paths.
		 */
		void                              applyDefaultDirectories() const;
		/**
		 * @brief Applies locale/language settings.
		 */
		void                              applyLocalePreferences();
		/**
		 * @brief Applies notepad appearance/settings.
		 */
		void                              applyNotepadPreferences() const;
		/**
		 * @brief Applies list view presentation settings.
		 */
		void                              applyListViewPreferences();
		/**
		 * @brief Applies input control settings.
		 */
		void                              applyInputPreferences() const;
		/**
		 * @brief Applies notification settings.
		 */
		void                              applyNotificationPreferences() const;
		/**
		 * @brief Applies typing behavior settings.
		 */
		void                              applyTypingPreferences();
		/**
		 * @brief Applies regex-engine preferences.
		 */
		void                              applyRegexPreferences() const;
		/**
		 * @brief Applies icon and icon-placement preferences.
		 */
		void                              applyIconPreferences() const;
		/**
		 * @brief Applies font-metric compatibility preferences.
		 */
		void                              applyFontMetricPreferences() const;
		/**
		 * @brief Captures global default-font settings relevant to world view metric refresh.
		 */
		struct FontMetricApplySignature
		{
				QString defaultInputFont;
				int     defaultInputFontHeight{0};
				int     defaultInputFontWeight{0};
				int     defaultInputFontItalic{0};
				int     defaultInputFontCharset{0};
				QString defaultOutputFont;
				int     defaultOutputFontHeight{0};
				int     defaultOutputFontCharset{0};
		};

		/**
		 * @brief Applies activity-window preferences.
		 */
		void applyActivityPreferences() const;
		/**
		 * @brief Applies package/runtime deployment preferences.
		 */
		void applyPackagePreferences() const;
		/**
		 * @brief Applies miscellaneous preferences.
		 */
		void applyMiscPreferences() const;
		/**
		 * @brief Applies rendering pipeline preferences.
		 */
		void applyRenderingPreferences();
		/**
		 * @brief Schedules or stops periodic update checks from preferences.
		 */
		void configureUpdateCheckTimer();
		/**
		 * @brief Starts one update-check request.
		 * @param manual `true` for user-triggered checks.
		 * @param uiParent Preferred parent for user-facing dialogs when `manual`.
		 */
		void requestUpdateCheck(bool manual, QWidget *uiParent = nullptr);
		/**
		 * @brief Handles completion of one update-check request.
		 * @param manual `true` for user-triggered checks.
		 * @param payload Raw response payload.
		 * @param networkError Network error description (empty on success).
		 * @param httpStatus HTTP status code, or `0` when unavailable.
		 */
		void handleUpdateCheckResponse(bool manual, const QByteArray &payload, const QString &networkError,
		                               int httpStatus);
		/**
		 * @brief Shows modeless update-available dialog.
		 * @param currentVersion Running version string.
		 * @param version Available version string.
		 * @param changelog Release changelog text.
		 */
		void showUpdateAvailableDialog(const QString &currentVersion, const QString &version,
		                               const QString &changelog);
		/**
		 * @brief Sets visibility/enabled state of Help->Update action.
		 * @param visible Show and enable action when `true`.
		 */
		void setUpdateNowActionVisible(bool visible) const;
		/**
		 * @brief Downloads and applies the currently discovered update package.
		 */
		void handleUpdateQmudNow();
		/**
		 * @brief Applies skip-version preference for currently shown update version.
		 * @param version Version currently being prompted.
		 * @param skipWhenTrue Store skip preference when `true`.
		 */
		void applySkipVersionChoice(const QString &version, bool skipWhenTrue);
		/**
		 * @brief Returns active world runtime instances.
		 * @return Active world runtime list.
		 */
		[[nodiscard]] QVector<WorldRuntime *> activeWorldRuntimes() const;
		/**
		 * @brief Saves dirty worlds that have save-on-close enabled before shutdown/restart.
		 *
		 * This helper does not close windows; it only persists eligible world files.
		 *
		 * @param errorMessage Optional output error text when a save fails.
		 * @return `true` when all eligible worlds were saved successfully.
		 */
		[[nodiscard]] bool saveDirtyAutoSaveWorldsBeforeRestart(QString *errorMessage = nullptr) const;
		/**
		 * @brief Closes open world logs before reload/restart so postamble/compression runs.
		 * @param errorMessage Optional output error text when closing a log fails.
		 * @return `true` when all open world logs closed successfully.
		 */
		[[nodiscard]] bool closeOpenWorldLogsBeforeRestart(QString *errorMessage = nullptr) const;
		/**
		 * @brief Candidate world runtime and presentation for session-state persistence.
		 */
		struct SessionStateSaveCandidate
		{
				WorldRuntime *runtime{nullptr};
				WorldView    *view{nullptr};
				QString       filePath;
				QString       worldName;
				quint64       openSequence{0};
				bool          connected{false};
		};
		/**
		 * @brief Selects at most one session-state save candidate for each non-empty file path.
		 * @param candidates Candidate runtimes and their resolved session-state paths.
		 * @return Candidate indexes to save.
		 */
		[[nodiscard]] static QVector<int>
		selectSessionStateSaveCandidateIndexes(const QVector<SessionStateSaveCandidate> &candidates);
		/**
		 * @brief Saves per-world output/history session-state files before shutdown/restart.
		 * @param errorMessage Optional output error text when persistence fails.
		 * @return `true` when all eligible worlds were persisted successfully.
		 */
		[[nodiscard]] bool saveOpenWorldSessionStatesBeforeRestart(QString *errorMessage = nullptr) const;
		/**
		 * @brief Saves plugin state snapshots for open worlds before reload/restart.
		 * @param errorMessage Optional output error text when plugin-state capture fails.
		 * @return `true` when captures were accepted and published writes have drained.
		 */
		[[nodiscard]] bool saveOpenWorldPluginStatesBeforeRestart(QString *errorMessage = nullptr) const;
		/**
		 * @brief Loads global plugins into runtime context asynchronously.
		 * @param runtime Runtime receiving global plugin state.
		 * @param completion Completion callback invoked after load sequence finishes.
		 */
		void loadGlobalPlugins(WorldRuntime *runtime, const std::function<void()> &completion) const;
		/**
		 * @brief Startup UX helpers.
		 */
		void showTipDialog() const;
		/**
		 * @brief Displays startup tip if enabled.
		 */
		void showTipAtStartup() const;
		/**
		 * @brief Shows getting-started page when appropriate.
		 */
		void showGettingStartedIfNeeded() const;
		/**
		 * @brief Shows upgrade welcome dialog when required.
		 */
		void showUpgradeWelcomeIfNeeded() const;
		/**
		 * @brief Shows deferred upgrade dialog after scrollback restore counter reaches zero.
		 */
		void maybeShowDeferredUpgradeWelcomeAfterStartupRestores() const;
		/**
		 * @brief Performs data backup when upgrading older installs.
		 * @param previousVersion Previously stored application version.
		 * @param firstTime `true` when this is first launch after install/migration.
		 */
		void backupDataOnUpgradeIfNeeded(int previousVersion, bool firstTime) const;
		/**
		 * @brief Finalizes startup once all prerequisites are complete.
		 */
		void finalizeStartupIfReady();
		/**
		 * @brief Opens queued application file requests in arrival order and enables immediate dispatch.
		 */
		void enableFileAssociationDispatch();
		/**
		 * @brief Validates and opens one OS file request inside the captured QMud home directory.
		 * @param path Native file path supplied by the operating system.
		 * @param suppressAutoConnect Suppress preference-driven automatic connection for this open request.
		 * @return `true` when the path passed containment checks and the document opened.
		 */
		bool dispatchFileAssociationRequest(const QString &path, bool suppressAutoConnect = false);
		/**
		 * @brief Resolves an exact native file-association path and enforces the captured QMud-home boundary.
		 * @param qmudHome Captured QMud home directory.
		 * @param path Exact native path supplied by the operating system.
		 * @param resolvedPath Receives the canonical file path on success.
		 * @param error Receives a diagnostic on failure.
		 * @return `true` for an existing regular file whose canonical target is inside QMud home.
		 */
		[[nodiscard]] static bool resolveFileAssociationFile(const QString &qmudHome, const QString &path,
		                                                     QString *resolvedPath, QString *error = nullptr);
		/**
		 * @brief Opens a document with an explicit recent-file update policy.
		 * @param path Document path.
		 * @param recentFileUpdate Recent-file update policy applied after a successful open.
		 * @param autoConnectPolicy Preference-driven automatic-connect policy for this open.
		 * @return `true` when the document opens successfully.
		 */
		bool                      openDocumentFile(const QString &path, RecentFileUpdate recentFileUpdate,
		                                           InitialAutoConnectPolicy autoConnectPolicy);
		/**
		 * @brief Opens multiple worlds with an explicit recent-file update policy.
		 * @param items World file list.
		 * @param activateFirstOnly Activate only the first opened world when `true`.
		 * @param recentFileUpdate Recent-file update policy applied after each successful open.
		 */
		void                      openWorldsFromList(const QStringList &items, bool activateFirstOnly,
		                                             RecentFileUpdate recentFileUpdate);
		/**
		 * @brief Opens one already-resolved document path with an explicit recent-file update policy.
		 * @param resolvedPath Exact resolved document path.
		 * @param recentFileUpdate Recent-file update policy applied after a successful open.
		 * @param autoConnectPolicy Preference-driven automatic-connect policy for this open.
		 * @return `true` when the document opens successfully.
		 */
		bool openResolvedDocumentFile(const QString &resolvedPath, RecentFileUpdate recentFileUpdate,
		                              InitialAutoConnectPolicy autoConnectPolicy);
		/**
		 * @brief Moves one successfully opened document to the front of the persisted recent-file list.
		 * @param resolvedPath Exact resolved document path.
		 */
		void recordRecentFile(const QString &resolvedPath) const;
		/**
		 * @brief Parses reload startup arguments from process command line.
		 */
		void detectReloadStartupArguments();
		/**
		 * @brief Deletes stale reload state file when startup is not reload-mode.
		 */
		void cleanupReloadStateOnNormalStartup() const;
		/**
		 * @brief Executes startup recovery for reload-mode launches.
		 * @return `true` when recovery path completed.
		 */
		bool recoverReloadStartupState();
		/**
		 * @brief Opens one runtime/window pair from serialized reload world state.
		 * @param worldState Serialized world state.
		 * @param activateWindow Activate the recovered world window immediately when `true`.
		 * @param runtime Output runtime pointer.
		 * @param view Optional output world view pointer.
		 * @return `true` when world opening succeeds.
		 */
		bool openWorldForReloadRecovery(const ReloadWorldState &worldState, bool activateWindow,
		                                WorldRuntime **runtime, WorldView **view = nullptr);
		/**
		 * @brief Creates another presentation for an existing runtime.
		 * @param runtime Runtime shared by the new presentation.
		 * @param source Existing presentation used for title and window state.
		 * @param activateWindow Activate the new presentation when `true`.
		 * @return Created observer window, or `nullptr` on invalid input.
		 */
		WorldChildWindow *createWorldObserverWindow(WorldRuntime *runtime, const WorldChildWindow *source,
		                                            bool activateWindow) const;
		/**
		 * @brief Reconnects recovered runtime for `park_reconnect` fallback.
		 * @param runtime Runtime to reconnect.
		 * @param worldState Serialized host/port policy data.
		 * @param closeSocketFirst Close inherited socket before reconnect when `true`.
		 */
		static void       reconnectRecoveredWorld(WorldRuntime *runtime, const ReloadWorldState &worldState,
		                                          bool closeSocketFirst);
		/**
		 * @brief Creates and shows splash screen.
		 */
		void              showSplashScreen();
		/**
		 * @brief Hides splash screen.
		 */
		void              hideSplashScreen();
		/**
		 * @brief Synchronizes AppImage payload skeleton files.
		 * @param startupDir Startup directory path.
		 */
		static void       syncAppImageSkeleton(const QString &startupDir);
		/**
		 * @brief Synchronizes macOS bundle payload files.
		 * @param startupDir Startup directory path.
		 */
		static void       syncMacBundlePayload(const QString &startupDir);

		/**
		 * @brief Low-level preferences DB helpers.
		 * @param sql SQL statement text.
		 * @param showError Show query errors in UI/log when `true`.
		 * @return SQLite-style result code.
		 */
		[[nodiscard]] int dbExecute(const QString &sql, bool showError = false) const;
		/**
		 * @brief Executes simple SQL query returning one string.
		 * @param sql SQL query text.
		 * @param result Output string result.
		 * @param showError Show query errors in UI/log when `true`.
		 * @param defaultValue Value to use when query returns empty/missing data.
		 * @return SQLite-style result code.
		 */
		int               dbSimpleQuery(const QString &sql, QString &result, bool showError = false,
		                                const QString &defaultValue = QString()) const;
		/**
		 * @brief Reads integer value from preferences DB.
		 * @param section Preferences section name.
		 * @param entry Preferences key name.
		 * @param defaultValue Value returned when key is missing.
		 * @return Stored integer value, or `defaultValue`.
		 */
		[[nodiscard]] int dbGetInt(const QString &section, const QString &entry, int defaultValue = 0) const;
		/**
		 * @brief Writes integer value to preferences DB.
		 * @param section Preferences section name.
		 * @param entry Preferences key name.
		 * @param value Integer value to store.
		 * @return SQLite-style result code.
		 */
		[[nodiscard]] int dbWriteInt(const QString &section, const QString &entry, int value) const;
		/**
		 * @brief Reads string value from preferences DB.
		 * @param section Preferences section name.
		 * @param entry Preferences key name.
		 * @param defaultValue Value returned when key is missing.
		 * @return Stored string value, or `defaultValue`.
		 */
		[[nodiscard]] QString dbGetString(const QString &section, const QString &entry,
		                                  const QString &defaultValue = QString()) const;
		/**
		 * @brief Writes string value to preferences DB.
		 * @param section Preferences section name.
		 * @param entry Preferences key name.
		 * @param value String value to store.
		 * @return SQLite-style result code.
		 */
		[[nodiscard]] int     dbWriteString(const QString &section, const QString &entry,
		                                    const QString &value) const;
		/**
		 * @brief Escapes string for SQL literal usage.
		 * @param input Raw string input.
		 * @return SQL-literal-safe string.
		 */
		static QString        escapeSql(const QString &input);

		/**
		 * @brief Command handlers for main-window actions.
		 */
		void                  handleAppAbout();
		/**
		 * @brief Handles File->New action.
		 */
		void                  handleFileNew();
		/**
		 * @brief Handles Help->Getting Started action.
		 */
		void                  handleHelpGettingStarted() const;
		/**
		 * @brief Handles Help->Contents action.
		 */
		void                  handleHelpContents() const;
		/**
		 * @brief Handles Edit->Colour Picker action.
		 */
		void                  handleEditColourPicker() const;
		/**
		 * @brief Handles Copy action.
		 */
		void                  handleCopy() const;
		/**
		 * @brief Handles Copy as HTML action.
		 */
		void                  handleCopyAsHtml() const;
		/**
		 * @brief Handles Quick Connect action.
		 */
		void                  handleQuickConnect();
		/**
		 * @brief Handles connect-or-reconnect action.
		 */
		void                  handleConnectOrReconnect() const;
		/**
		 * @brief Handles connect action.
		 */
		void                  handleConnect() const;
		/**
		 * @brief Handles disconnect action.
		 */
		void                  handleDisconnect() const;
		/**
		 * @brief Handles game minimize action.
		 */
		void                  handleGameMinimize() const;
		/**
		 * @brief Handles log-session action.
		 */
		void                  handleLogSession() const;
		/**
		 * @brief Handles reload-QMud action with socket handoff/reconnect policies.
		 * @param persistRuntimePreferences Persist current QMud DB-backed runtime preferences.
		 * @param autoConfirmReload Skip confirmation and discard open Preferences edits for this request.
		 * @param executablePath Requested replacement executable, or empty for the normal executable.
		 * @param restartFallback Runs if the attempt returns, after reload cleanup; retained during deferral.
		 */
		void handleReloadQmud(bool persistRuntimePreferences = true, bool autoConfirmReload = false,
		                      QString executablePath = {}, std::function<void()> restartFallback = {});
		/**
		 * @brief Handles explicit MUSHclient directory import.
		 */
		void handleImportFromMushclient();
		/**
		 * @brief Saves runtime state before a process restart.
		 * @param title Dialog title used for errors.
		 * @param persistRuntimePreferences Persist current QMud DB-backed runtime preferences.
		 * @return `true` when state was prepared.
		 */
		[[nodiscard]] bool prepareForApplicationRestart(const QString &title, bool persistRuntimePreferences);
		/**
		 * @brief Reloads or restarts QMud after an import operation.
		 */
		void               reloadOrRestartAfterImport();
		/**
		 * @brief Handles output-find command variants.
		 * @param again Repeat previous find operation.
		 * @param forceDirection Force search direction when `true`.
		 * @param forwards Search forward when `true`, backward otherwise.
		 */
		void               handleOutputFind(bool again, bool forceDirection, bool forwards) const;
		/**
		 * @brief Activates notepad by title.
		 * @param title Notepad title.
		 * @return `true` when a matching notepad is activated.
		 */
		[[nodiscard]] bool activateNotepad(const QString &title) const;
		/**
		 * @brief Appends/replaces notepad content.
		 * @param title Notepad title.
		 * @param text Text payload.
		 * @param replace Replace existing content when `true`; append otherwise.
		 * @return `true` when destination notepad is found or created successfully.
		 */
		[[nodiscard]] bool appendToNotepad(const QString &title, const QString &text, bool replace) const;
		/**
		 * @brief Sends text to notepad, replacing existing content.
		 * @param title Notepad title.
		 * @param text Text payload.
		 * @return `true` when destination notepad is found or created successfully.
		 */
		[[nodiscard]] bool sendToNotepad(const QString &title, const QString &text) const;
		/**
		 * @brief Applies app-level initialization to a new world runtime.
		 * @param runtime Runtime to initialize.
		 */
		void               initializeWorldRuntime(WorldRuntime *runtime) const;
		/**
		 * @brief Applies ordinary initialization and the Native GMCP default for a genuinely new world.
		 * @param runtime Runtime to initialize without changing how connection fields are supplied.
		 */
		void               initializeNewWorldRuntime(WorldRuntime *runtime) const;
		/**
		 * @brief Emits startup banner lines to runtime output.
		 * @param runtime Runtime that receives startup banner output.
		 */
		static void        emitStartupBanner(WorldRuntime *runtime);
		/**
		 * @brief Opens and initializes one world document.
		 * @param path World-document path.
		 * @param autoConnectPolicy Preference-driven automatic-connect policy for this open.
		 * @param recoveredRuntime Runtime with its connection state already restored, or null for normal opens.
		 * @return `true` when world document opens successfully.
		 */
		bool               openWorldDocument(const QString &path, InitialAutoConnectPolicy autoConnectPolicy,
		                                     WorldRuntime *recoveredRuntime = nullptr);
		/**
		 * @brief Resolves world session-state directory under the data directory.
		 * @return Absolute world session-state directory path.
		 */
		[[nodiscard]] QString worldSessionStateDirectoryPath() const;
		/**
		 * @brief Resolves one world's session-state file path.
		 * @param runtime World runtime.
		 * @return Absolute session-state file path (empty when unresolved).
		 */
		[[nodiscard]] QString worldSessionStateFilePath(const WorldRuntime *runtime) const;
		/**
		 * @brief Persists one world's session-state file on a worker thread.
		 * @param runtime World runtime.
		 * @param view World view.
		 * @param completion Completion callback executed on the GUI thread.
		 */
		void saveWorldSessionStateAsync(WorldRuntime *runtime, const WorldView *view,
		                                std::function<void(bool, const QString &)> completion) const;
		/**
		 * @brief Loads one world's session state on a worker thread and applies it.
		 * @param runtime World runtime.
		 * @param view World view.
		 * @param forceReadSessionState Force reading existing session-state file regardless of user
		 * persistence toggles.
		 * @param completion Completion callback executed on the GUI thread.
		 */
		void restoreWorldSessionStateAsync(WorldRuntime *runtime, WorldView *view, bool forceReadSessionState,
		                                   std::function<void(bool, const QString &)> completion) const;
		/**
		 * @brief Loads one world's session state and waits for completion.
		 * @param runtime World runtime.
		 * @param view World view.
		 * @param errorMessage Optional output error text.
		 * @param forceReadSessionState Force reading existing session-state file regardless of user
		 * persistence toggles.
		 * @return `true` on success.
		 */
		[[nodiscard]] bool restoreWorldSessionStateSync(WorldRuntime *runtime, WorldView *view,
		                                                QString *errorMessage          = nullptr,
		                                                bool     forceReadSessionState = false) const;
		/**
		 * @brief Emits startup banner and runs async plugin startup pipeline after session-state restore.
		 * @param runtime World runtime.
		 * @param completion Completion callback invoked after pending plugin installs commit.
		 */
		void runWorldStartupPostRestore(WorldRuntime *runtime, std::function<void()> completion) const;
		/**
		 * @brief Auto-connects runtime when settings and execution policy request it.
		 * @param runtime Runtime to auto-connect.
		 * @param suppressForOpen Suppress automatic connection for this individual open request.
		 */
		void maybeAutoConnectWorld(WorldRuntime *runtime, bool suppressForOpen = false) const;
		/**
		 * @brief Displays the current tracked scrollback-restore count.
		 */
		void showRestoreScrollbackStatus() const;
		void beginRestoreScrollbackStatus() const;
		void preseedRestoreScrollbackStatus(int count) const;
		void endRestoreScrollbackStatus() const;
		/**
		 * @brief Opens or raises the one modeless Preferences editor for a world.
		 * @param runtime World whose staged settings are edited.
		 * @param page Initial or explicitly requested page index.
		 * @return Existing or newly created editor, or null for a closing world.
		 */
		WorldPreferencesDialog *showWorldPreferences(WorldRuntime *runtime, int page);
		/**
		 * @brief Checks or discards open Preferences editors before process replacement.
		 * @param title Existing restart or reload action title.
		 * @param discard Reject staged edits and cancel child operations instead of blocking the action.
		 * @return True when no Preferences editor remains open.
		 */
		bool                    preferencesClosedForRestart(const QString &title, bool discard = false);
		QHash<WorldRuntime *, QPointer<WorldPreferencesDialog>> m_worldPreferences;
		/**
		 * @brief Completes or discards a world's initial Preferences exactly once.
		 * @param runtime Provisional world whose editor finished.
		 * @param result Accepted or rejected editor result.
		 */
		void completeNewWorldConfiguration(WorldRuntime *runtime, int result);
		/**
		 * @brief Releases a discarded runtime after its primary binding has ended.
		 * @param runtime Provisional runtime whose owner has detached or been destroyed.
		 */
		void releaseNewWorldConfiguration(WorldRuntime *runtime);
		/**
		 * @brief Creation context retained through editor replacement and window destruction.
		 */
		struct NewWorldConfiguration
		{
				QPointer<MainWindow>       frame;
				QPointer<WorldChildWindow> window;
				QPointer<WorldRuntime>     previouslyActiveRuntime;
				bool                       suppressAutoConnect{false};
				bool                       discarding{false};
		};
		QHash<WorldRuntime *, NewWorldConfiguration> m_newWorldConfigurations;

		MainWindow                                  *m_mainWindow{nullptr};
		QDateTime                                    m_whenClientStarted;
		QString                                      m_version;
		QString                                      m_workingDir;
		QString                                      m_fileBrowsingDir;
		QString                                      m_preferencesDatabaseName;
		QString                                      m_locale;
		QString                                      m_translatorFile;
		QMap<QString, int>                           m_globalIntPrefs;
		QMap<QString, QString>                       m_globalStringPrefs;
		WorldViewGlobalSettings                      m_worldViewGlobalSettings;
		QString                                      m_luaScript;
		QString                                      m_pluginsDirectory;
		QString                                      m_fixedPitchFont;
		QString                                      m_lastGlobalChangeFrom;
		QString                                      m_lastGlobalChangeTo;
		QString                                      m_lastGlobalReplaceFind;
		QString                                      m_lastGlobalReplaceReplace;
		QString                                      m_lastFunctionListFilter;
		QString                                      m_lastQuickConnectWorldName;
		QString                                      m_lastQuickConnectHost;
		QString                                      m_lastDebugWorldInput;
		quint16                                      m_lastQuickConnectPort{4000};
		bool                                         m_lastGlobalReplaceRegexp{false};
		bool                                         m_lastGlobalReplaceEachLine{false};
		bool                                         m_lastGlobalReplaceEscapeSequences{false};
		QString                                      m_lastMapperSpecialAction;
		QString                                      m_lastMapperSpecialReverse;
		QString                                      m_lastSendToAllWorlds;
		QString                                      m_asciiArtText;
		QString                                      m_printSetupPrinterName;
		QPageLayout                                  m_printSetupLayout;
		bool                                         m_echoSendToAll{true};
		bool                                         m_hasPrintSetup{false};
		QStringList                                  m_recallFindHistory;
		QString                                      m_recallLinePreamble;
		bool                                         m_recallMatchCase{false};
		bool                                         m_recallRegexp{false};
		bool                                         m_recallCommands{true};
		bool                                         m_recallOutput{true};
		bool                                         m_recallNotes{true};
		QHash<class WorldRuntime *, int>             m_savedWrapColumns;
		bool                                         m_autoOpen{true};
		NewDocumentType                              m_typeOfNewDocument{eNormalNewDocument};
		QSplashScreen                               *m_splash{nullptr};
		bool                                         m_deferMainWindowShowUntilSplash{false};
		bool                                         m_showMainWindowMaximizedAfterSplash{false};
		bool                                         m_splashMinDelayElapsed{false};
		bool                                         m_initializeFinished{false};
		bool                                         m_initializeSucceeded{false};
		bool                                         m_soundInitializationResolved{false};
		bool                                         m_startupFinalized{false};
		bool                                         m_fileAssociationDispatchReady{false};
		bool                                         m_startupFirstTime{false};
		QList<PendingFileAssociationRequest>         m_pendingFileAssociationRequests;
		bool                                         m_startupNeedsUpgradeWelcome{false};
		mutable bool                                 m_deferUpgradeWelcomeUntilStartupRestores{false};
		mutable bool                                 m_startupRestoreDispatchComplete{false};
		QTranslator                                 *m_qtTranslator{nullptr};
		lua_State                                   *m_translatorLua{nullptr};
#ifdef QMUD_ENABLE_LUA_SCRIPTING
		struct IdleSpellCheckerState
		{
				lua_State          *state{nullptr};
				const WorldRuntime *worldOwner{nullptr};
				QThread            *ownerThread{nullptr};
				quint64             generation{0};
		};

		QVector<IdleSpellCheckerState>      m_idleSpellCheckerStates;
		QSet<QThread *>                     m_spellCheckerOwnerThreads;
		QHash<QThread *, QPointer<QObject>> m_spellCheckerThreadCleanupContexts;
		QSet<const WorldRuntime *>          m_spellCheckerWorldOwners;
		QMutex                              m_spellCheckerPoolMutex;
		QWaitCondition                      m_spellCheckerStorageReady;
		QThread                            *m_spellCheckerStorageInitializationThread{nullptr};
		quint64                             m_spellCheckerGeneration{1};
		bool                                m_spellCheckerStorageInitialized{false};
		bool                                m_spellCheckerStorageInitializationInProgress{false};
#endif
		mutable QRecursiveMutex          m_luaStateMutex;
		mutable QRecursiveMutex          m_globalPrefsMutex;
		mutable QRecursiveMutex          m_sharedLookupMutex;
		QVector<QMudColorRef>            m_xterm256Colours = QVector<QMudColorRef>(256);
		QHash<QString, MapDirection>     m_mapDirections;
		QScopedPointer<NameGenerator>    m_nameGenerator;
		std::unique_ptr<SoundEngine>     m_soundEngine;
		QSqlDatabase                     m_db;
		QString                          m_dbConnectionName;
		ActivityDocument                *m_activityDoc{nullptr};
		std::atomic<qint64>              m_uniqueNumber{0};
		QRandomGenerator                 m_rng{1u};
		mutable QMutex                   m_rngMutex;
		mutable int                      m_restoreScrollbackInFlight{0};
		mutable int                      m_restoreScrollbackPreseedBudget{0};
		mutable QPointer<WorldRuntime>   m_restoreScrollbackStatusRuntime;
		mutable QString                  m_restoreScrollbackStatusPrevious;
		quint64                          m_reloadRecoveryStatusOverrideToken{0};
		mutable bool                     m_hasFontMetricApplySignature{false};
		mutable FontMetricApplySignature m_lastFontMetricApplySignature;
		bool                             m_batchOpeningWorldList{false};
		bool                             m_batchWorldListActivatedFirst{false};
		int                              m_nextNewWorldActivationOverride{-1};
		bool                             m_suppressAutoConnect{false};
		const bool                       m_disableAutoConnectForExecution;
		bool                             m_soundAvailableForExecution;
		bool                             m_reloadInProgress{false};
		bool                             m_restartPreparationActive{false};
		QTimer                          *m_updateCheckTimer{nullptr};
		QNetworkAccessManager           *m_updateNetworkManager{nullptr};
		QPointer<QDialog>                m_updateAvailableDialog;
		QPointer<QWidget>                m_updateUiParent;
		QString                          m_availableUpdateVersion;
		QString                          m_availableUpdateChangelog;
		QString                          m_availableUpdateAssetUrl;
		QString                          m_availableUpdateAssetName;
		QString                          m_availableUpdateAssetSha256;
		bool                             m_updatePackageDownloadInProgress{false};
		bool                             m_updateCheckInProgress{false};
		bool                             m_reloadLaunchRequested{false};
		int                              m_reloadAttempts{0};
		int                              m_reloadExecFailures{0};
		int                              m_reloadRecoveryRuns{0};
		int                              m_reloadRecoveryReattached{0};
		int                              m_reloadRecoveryReconnectQueued{0};
		QString                          m_reloadStatePathArg;
		QString                          m_reloadTokenArg;
};

#endif // QMUD_APPCONTROLLER_H

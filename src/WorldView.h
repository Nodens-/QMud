/*
 * QMud Project
 * Copyright (c) 2026 Panagiotis Kalogiratos (Nodens)
 *
 * File: WorldView.h
 * Role: World output-view interfaces for rendered text display, selection, and visual interaction within a world
 * window.
 */

#ifndef QMUD_WORLDVIEW_H
#define QMUD_WORLDVIEW_H

#include "AccessibleTextUtils.h"
#include "WorldOptions.h"
#include "WorldOutputRenderModel.h"
#include "WorldRuntime.h"
#include "WorldViewGlobalSettings.h"
#include "helpers/PagedIndexedRingBuffer.h"

#include <QCache>
#include <QElapsedTimer>
#include <QFont>
#include <QHash>
// ReSharper disable once CppUnusedIncludeDirective
#include <QKeySequence>
#include <QList>
#include <QMetaObject>
// ReSharper disable once CppUnusedIncludeDirective
#include <QPair>
#include <QPoint>
#include <QRegion>
#include <QRegularExpression>
#include <QScopedPointer>
// ReSharper disable once CppUnusedIncludeDirective
#include <QSet>
#include <QString>
#include <QTextLayout>
// ReSharper disable once CppUnusedIncludeDirective
#include <QVector>
#include <QWidget>

#include <array>
#include <memory>
#include <optional>
#include <span>

class QPlainTextEdit;
class WrapTextBrowser;
class InputTextEdit;
class WorldRuntime;
class QSplitter;
class QScrollBar;
class QWidget;
class QTimer;
class QWheelEvent;
class QMouseEvent;
class QPainter;
class WorldOutputCanvas;
class WorldOutputAccessible;
class tst_WorldView_Basic;
class tst_WorldRuntime_PluginLifecycle;
class tst_WorldObserverLifecycle;

/**
 * @brief Installs the custom accessibility factory for native world output widgets.
 */
void qmudInstallWorldOutputAccessibility();

/**
 * @brief Stateful options and cursor data for command-history find operations.
 */
struct CommandHistoryFindState
{
		QStringList        history;
		QString            title{QStringLiteral("Find in command history...")};
		QString            lastFindText;
		bool               matchCase{false};
		bool               forwards{false};
		bool               regexp{false};
		bool               again{false};
		int                currentLine{0};
		QRegularExpression regex;
};

/**
 * @brief Composite widget for world output, input, and interaction state.
 *
 * Renders styled lines, handles input editing/history, and forwards user
 * interactions to the world runtime/command processor.
 */
class WorldView : public QWidget
{
		Q_OBJECT

	public:
		/** @brief Smallest supported scrollback split-view divider width in pixels. */
		static constexpr int kMinimumSplitViewDividerWidth = 1;
		/** @brief Default scrollback split-view divider width in pixels. */
		static constexpr int kDefaultSplitViewDividerWidth = 1;
		/** @brief Largest supported scrollback split-view divider width in pixels. */
		static constexpr int kMaximumSplitViewDividerWidth = 200;

		/**
		 * @brief Creates world output/input composite widget.
		 * @param parent Optional Qt parent widget.
		 */
		explicit WorldView(QWidget *parent = nullptr);
		/**
		 * @brief Destroys world view and owned UI resources.
		 */
		~WorldView() override;

		/**
		 * @brief Runtime binding, output append, and history helpers.
		 * @param name World display name.
		 */
		void                        setWorldName(const QString &name);
		/**
		 * @brief Binds runtime and installs active signal handlers.
		 * @param runtime Runtime instance to bind.
		 */
		void                        setRuntime(WorldRuntime *runtime);
		/**
		 * @brief Binds runtime observer hooks without ownership change.
		 * @param runtime Runtime instance to observe.
		 */
		void                        setRuntimeObserver(WorldRuntime *runtime);
		/**
		 * @brief Switches this presentation to or from passive buffer-view mode.
		 * @param passive When `true`, only buffer selection and navigation remain available.
		 */
		void                        setPassiveBufferView(bool passive);
		/**
		 * @brief Returns currently bound runtime.
		 * @return Bound runtime pointer, or `nullptr` when unbound.
		 */
		[[nodiscard]] WorldRuntime *runtime() const;
		/**
		 * @brief Enables/disables local no-echo mode in input UI.
		 * @param enabled Enable no-echo display mode when `true`.
		 */
		void                        setNoEcho(bool enabled);
		/**
		 * @brief Adds hyperlink text to command history.
		 * @param text Hyperlink text to append.
		 */
		void                        addHyperlinkToHistory(const QString &text);
		/**
		 * @brief Adds history entry bypassing no-echo filtering.
		 * @param text Command text to append.
		 */
		void                        addToHistoryForced(const QString &text);
		/**
		 * @brief Changes primary or standalone output pause state; runtime observers remain unfrozen.
		 * @param frozen Pause output following when `true`.
		 */
		void                        setFrozen(bool frozen);
		/**
		 * @brief Returns frozen output state.
		 * @return `true` when output is currently frozen.
		 */
		[[nodiscard]] bool          isFrozen() const;
		/**
		 * @brief Returns this presentation's last requested output line.
		 * @return Last one-based line number used by Go To Line.
		 */
		[[nodiscard]] int           lastGoToLine() const;
		/**
		 * @brief Records this presentation's last requested output line.
		 * @param line One-based output line number.
		 */
		void                        setLastGoToLine(int line);
		/**
		 * @brief Appends plain output text.
		 * @param text Text to append.
		 * @param newLine Append newline after text when `true`.
		 */
		void                        appendOutputText(const QString &text, bool newLine = true);
		/**
		 * @brief Appends styled output text.
		 * @param text Text to append.
		 * @param spans Style spans aligned to `text`.
		 * @param newLine Append newline after text when `true`.
		 */
		void    appendOutputTextStyled(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
		                               bool newLine = true);
		/**
		 * @brief Appends note text line.
		 * @param text Text to append.
		 * @param newLine Append newline after text when `true`.
		 */
		void    appendNoteText(const QString &text, bool newLine = true);
		/**
		 * @brief Appends styled note text line.
		 * @param text Text to append.
		 * @param spans Style spans aligned to `text`.
		 * @param newLine Append newline after text when `true`.
		 */
		void    appendNoteTextStyled(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
		                             bool newLine = true);
		/**
		 * @brief Appends a horizontal-rule output line.
		 */
		void    appendHorizontalRule();
		/**
		 * @brief Pastes command text using input rules and returns normalized text.
		 * @param text Raw pasted text.
		 * @return Normalized text that was inserted/sent.
		 */
		QString pasteCommand(const QString &text);
		/**
		 * @brief Pushes current input command to processing path.
		 * @return Command text that was dispatched.
		 */
		QString pushCommand();
		/**
		 * @brief Updates partial output line preview.
		 * @param text Partial line text.
		 * @param spans Style spans for the partial line.
		 */
		void updatePartialOutputText(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans = {});
		/**
		 * @brief Updates partial output from an authoritative runtime revision.
		 * @param text Partial line text.
		 * @param spans Style spans for the partial line.
		 * @param partialLineRevision Stable identity of the partial line update.
		 */
		void updateRuntimePartialOutputText(const QString                          &text,
		                                    const QVector<WorldRuntime::StyleSpan> &spans,
		                                    quint64                                 partialLineRevision);
		/**
		 * @brief Clears pending partial output line state.
		 */
		void clearPartialOutput();
		/**
		 * @brief Rebinds partial-output anchors when the partial acquires a runtime-line identity.
		 * @param partialLineRevision Stable identity of the reserved partial line.
		 * @param runtimeLineNumber Stable reserved runtime line number.
		 */
		void reservePartialOutputAsRuntimeLine(quint64 partialLineRevision, qint64 runtimeLineNumber) const;
		/**
		 * @brief Replaces the current partial-output identity with its completed runtime line.
		 * @param partialLineRevision Stable identity of the completed partial line.
		 * @param runtimeLineNumber Stable runtime line number created from the partial output.
		 */
		void completePartialOutputAsRuntimeLine(quint64 partialLineRevision, qint64 runtimeLineNumber);
		/**
		 * @brief Commits pending incoming partial output into the runtime line buffer.
		 * @return `true` when a partial line was committed.
		 */
		bool commitPendingIncomingPartialOutput() const;
		/**
		 * @brief Refreshes output presentation after runtime-owned line buffer changes.
		 */
		void notifyRuntimeOutputLineChanged();
		/**
		 * @brief Restitches output presentation after one runtime line changes content.
		 * @param runtimeLineIndex Zero-based runtime line index to restitch.
		 */
		void notifyRuntimeOutputLineChanged(int runtimeLineIndex);
		/**
		 * @brief Presents one or more newly appended runtime tail lines.
		 * @param firstAppendedIndex Zero-based inclusive start of the appended runtime range.
		 * @param lastAppendedIndexExclusive Zero-based exclusive end of the appended runtime range.
		 * @param structuralEdits Ordered physical-buffer edits since the preceding presentation state.
		 * @param removedHeadCount Number of entries evicted from the previously presented runtime head.
		 */
		void
		notifyRuntimeOutputLineAppended(int firstAppendedIndex, int lastAppendedIndexExclusive,
		                                std::span<const WorldRuntime::OutputBufferEdit> structuralEdits  = {},
		                                int                                             removedHeadCount = 0);
		/**
		 * @brief Restitches output presentation after runtime changes a known buffer range.
		 * @param runtimeLineIndex Zero-based runtime line index where restitching starts.
		 * @param runtimeLineEndExclusive First runtime index known to be unchanged, or `-1` when unknown.
		 * @param structuralEdits Ordered physical-buffer edits since the preceding presentation state.
		 * @param removedHeadCount Number of entries evicted from the previously presented runtime head.
		 */
		void
		notifyRuntimeOutputRangeChanged(int runtimeLineIndex, int runtimeLineEndExclusive,
		                                std::span<const WorldRuntime::OutputBufferEdit> structuralEdits  = {},
		                                int                                             removedHeadCount = 0);
		/**
		 * @brief Rebuilds visible output from the attached runtime or standalone stored lines.
		 * @param lines Standalone line entries to render when no runtime is attached.
		 */
		void rebuildOutputFromLines(const IndexedRingBuffer<WorldRuntime::LineEntry> &lines);
		void rebuildOutputFromLines(const QVector<WorldRuntime::LineEntry> &lines);
		/**
		 * @brief Restores the attached runtime buffer or standalone persisted output lines.
		 * @param lines Standalone persisted entries to restore when no runtime is attached.
		 */
		void restoreOutputFromPersistedLines(const IndexedRingBuffer<WorldRuntime::LineEntry> &lines);
		void restoreOutputFromPersistedLines(const QVector<WorldRuntime::LineEntry> &lines);
		/**
		 * @brief Builds runtime render/layout caches for current viewport proactively.
		 */
		void primeNativeOutputCaches() const;
		/**
		 * @brief Marks whether this view's output widgets are currently presented to the user.
		 * @param exposed `true` when physical scrollbar and repaint updates should be applied.
		 */
		void setOutputPresentationExposed(bool exposed);
		/**
		 * @brief Returns whether physical output presentation is currently exposed.
		 * @return `true` when output widgets receive presentation updates.
		 */
		[[nodiscard]] bool            outputPresentationExposed() const;
		/**
		 * @brief Echoes user input text into output stream.
		 * @param text Input text to echo.
		 */
		void                          echoInputText(const QString &text);
		/**
		 * @brief Returns current output lines as plain strings.
		 * @return Plain-text output lines.
		 */
		[[nodiscard]] QStringList     outputLines() const;
		/**
		 * @brief Returns true when output is scrolled to end.
		 * @return `true` when output is at buffer end.
		 */
		[[nodiscard]] bool            isAtBufferEnd() const;
		/**
		 * @brief Selects entire output line by zero-based index.
		 * @param zeroBasedLine Zero-based line index.
		 */
		void                          selectOutputLine(int zeroBasedLine) const;
		/**
		 * @brief Performs output find/next operation.
		 * @param again Continue from previous find state when `true`.
		 * @return `true` when a match is found.
		 */
		bool                          doOutputFind(bool again);
		/**
		 * @brief Sets output find direction.
		 * @param forwards Search forward when `true`, backward otherwise.
		 */
		void                          setOutputFindDirection(bool forwards);
		/**
		 * @brief Returns true when output find history exists.
		 * @return `true` when output-find history exists.
		 */
		[[nodiscard]] bool            hasOutputFindHistory() const;
		/**
		 * @brief Opens command history dialog.
		 */
		void                          showCommandHistoryDialog();
		/**
		 * @brief Returns mutable command-history find state.
		 * @return Mutable command-history find state.
		 */
		CommandHistoryFindState      *commandHistoryFindState();
		/**
		 * @brief Sends selected command from history.
		 * @param text Command text selected from history.
		 */
		void                          sendCommandFromHistory(const QString &text);
		/**
		 * @brief Returns command history entries.
		 * @return Command history entries.
		 */
		[[nodiscard]] QStringList     commandHistoryList() const;
		/**
		 * @brief Replaces command history entries.
		 * @param historyEntries Restored command history entries.
		 */
		void                          setCommandHistoryList(const QStringList &historyEntries);
		/**
		 * @brief Clears command history buffer.
		 */
		void                          clearCommandHistory();
		/**
		 * @brief Returns true when command history has entries.
		 * @return `true` when command history is non-empty.
		 */
		[[nodiscard]] bool            hasCommandHistory() const;
		/**
		 * @brief Enables/disables background bleed mode.
		 * @param enabled Enable bleed mode when `true`.
		 */
		void                          setBleedBackground(bool enabled);
		/**
		 * @brief Sets the divider width used while scrollback split view is active.
		 * @param width Divider width in pixels, clamped to the supported preference range.
		 */
		void                          setSplitViewDividerWidth(int width);
		/**
		 * @brief Returns input selection start column.
		 * @return Input selection start column.
		 */
		[[nodiscard]] int             inputSelectionStartColumn() const;
		/**
		 * @brief Returns input selection end column.
		 * @return Input selection end column.
		 */
		[[nodiscard]] int             inputSelectionEndColumn() const;
		/**
		 * @brief Returns input editor widget pointer.
		 * @return Input editor widget.
		 */
		[[nodiscard]] QPlainTextEdit *inputEditor() const;
		/**
		 * @brief Scrolls output to beginning.
		 */
		void                          scrollOutputToStart();
		/**
		 * @brief Scrolls output to end.
		 */
		void                          scrollOutputToEnd();
		/**
		 * @brief Scrolls output one page up.
		 */
		void                          scrollOutputPageUp();
		/**
		 * @brief Scrolls output one page down.
		 */
		void                          scrollOutputPageDown();
		/**
		 * @brief Focuses input editor.
		 */
		void                          focusInput() const;
		/**
		 * @brief Scrolls output one line up.
		 */
		void                          scrollOutputLineUp();
		/**
		 * @brief Scrolls output one line down.
		 */
		void                          scrollOutputLineDown();
		/**
		 * @brief Recalls next command in history navigation.
		 */
		void                          recallNextCommand();
		/**
		 * @brief Recalls previous command in history navigation.
		 */
		void                          recallPreviousCommand();
		/**
		 * @brief Repeats last submitted command.
		 */
		void                          repeatLastCommand();
		/**
		 * @brief Recalls last word from history context.
		 */
		void                          recallLastWord();
		/**
		 * @brief Rebuilds cached global shortcut preferences used by this view.
		 */
		void                          applyShortcutPreferences();
		/**
		 * @brief Requests redraw/update for active miniwindows.
		 * @param forceFullRepaint Repaint the full miniwindow/output layer instead of changed bounds.
		 */
		void                          refreshMiniWindows(bool forceFullRepaint = false) const;
		/**
		 * @brief Notifies the view that miniwindow presentation state changed.
		 * @param effects Presentation work required by the accepted mutations.
		 */
		void   onMiniWindowsChanged(MiniWindowChangeEffects effects = MiniWindowChangeEffect::Visual |
		                                                              MiniWindowChangeEffect::Layout);
		/**
		 * @brief Synchronizes miniwindow presentation after a non-window layout policy changes.
		 * @param forceFullRepaint Repaint the complete miniwindow layers when `true`.
		 */
		void   synchronizeMiniWindowLayoutPolicyChange(bool forceFullRepaint = false);
		/**
		 * @brief Converts miniwindow-local point to global coordinates.
		 * @param window Miniwindow whose local coordinates are used.
		 * @param x Local x coordinate.
		 * @param y Local y coordinate.
		 * @return Corresponding global screen coordinate.
		 */
		QPoint miniWindowGlobalPosition(const MiniWindow *window, int x, int y) const;
		/**
		 * @brief Parses MXP send/hint payloads into context-menu action entries.
		 * @param rawHref Raw anchor href payload.
		 * @param rawHint Raw anchor tooltip payload.
		 * @return Ordered list of (`action`, `label`) entries.
		 */
		[[nodiscard]] static QVector<QPair<QString, QString>>
		                   parseMxpContextMenuActions(const QString &rawHref, const QString &rawHint);
		/**
		 * @brief Shows generic context menu at global position.
		 * @param globalPos Global screen position.
		 * @return `true` when a menu action was handled.
		 */
		bool               showContextMenuAtGlobalPos(const QPoint &globalPos);
		/**
		 * @brief Shows world context menu at global position.
		 * @param globalPos Global screen position.
		 * @return `true` when a menu action was handled.
		 */
		bool               showWorldContextMenuAtGlobalPos(const QPoint &globalPos);
		/**
		 * @brief Replays right-click event against miniwindow hotspots.
		 * @param globalPos Global click position.
		 * @return `true` when a hotspot handled the click.
		 */
		bool               replayMiniWindowRightClickAtGlobalPos(const QPoint &globalPos);
		/**
		 * @brief Handles world hotkey keypress.
		 * @param event Key event to process.
		 * @return `true` when the hotkey is consumed.
		 */
		bool               handleWorldHotkey(QKeyEvent *event);
		/**
		 * @brief Returns whether a key event has a registered world accelerator binding.
		 * @param event Key event to inspect.
		 * @return `true` when accelerator dispatch should preempt Qt shortcuts.
		 */
		[[nodiscard]] bool hasWorldAcceleratorBinding(const QKeyEvent *event) const;
		/**
		 * @brief Returns whether the world's `keypad_enable` option is on.
		 * @return `true` when keypad keys send the world's keypad entries.
		 */
		[[nodiscard]] bool         isWorldKeypadEnabled() const;
		/**
		 * @brief Returns the character of a Ctrl+keypad key (`0`-`9` `.` `/` `*` `-` `+`).
		 * @param event Key event to inspect.
		 * @return Keypad character, or a null character when the event is not Ctrl plus a keypad key.
		 */
		[[nodiscard]] static QChar ctrlKeypadCharacter(const QKeyEvent *event);
		/**
		 * @brief Returns whether a Ctrl+keypad key belongs to this world's keypad.
		 *
		 * Claimed keys preempt default shortcuts such as Ctrl+digit "Select World". A shortcut the user
		 * assigned always keeps the key, even when the world has a keypad entry for it.
		 * @param event Key event to inspect.
		 * @return `true` when keypad handling should preempt Qt shortcuts.
		 */
		[[nodiscard]] bool         claimsCtrlKeypadKey(const QKeyEvent *event) const;
		/**
		 * @brief Handles a claimed Ctrl+keypad key that was not sent, typing it when the keypad is off.
		 * @param event Key event to process.
		 * @return `true` when the key is consumed.
		 */
		bool                       handleUnsentCtrlKeypadKey(QKeyEvent *event);
		/**
		 * @brief Returns whether a key event is claimed by command option settings.
		 * @param event Key event to inspect.
		 * @return `true` when a command option shortcut should preempt Qt shortcuts.
		 */
		[[nodiscard]] bool hasCommandOptionShortcut(const QKeyEvent *event) const;
		/**
		 * @brief Handles command option shortcuts.
		 * @param event Key event to process.
		 * @return `true` when the shortcut is consumed.
		 */
		bool               handleCommandOptionShortcut(QKeyEvent *event);
		/**
		 * @brief Returns whether a key event is a command-history shortcut.
		 * @param event Key event to inspect.
		 * @return `true` when command-history routing should preempt Qt shortcuts.
		 */
		[[nodiscard]] bool hasCommandHistoryShortcut(const QKeyEvent *event) const;
		/**
		 * @brief Handles command-history shortcuts.
		 * @param event Key event to process.
		 * @return `true` when the shortcut is consumed.
		 */
		bool               handleCommandHistoryShortcut(QKeyEvent *event);
		/**
		 * @brief Output navigation shortcut action resolved from a key event.
		 */
		enum class OutputNavigationShortcut
		{
			None,     ///< No output navigation shortcut matched.
			Start,    ///< Scroll output to start.
			PageUp,   ///< Scroll output one page up.
			PageDown, ///< Scroll output one page down.
			End,      ///< Scroll output to end.
			LineUp,   ///< Scroll output one line up.
			LineDown, ///< Scroll output one line down.
		};
		/**
		 * @brief Resolves an output-navigation shortcut from a key event.
		 * @param event Key event to inspect.
		 * @return Matched output-navigation shortcut, or `None`.
		 */
		[[nodiscard]] OutputNavigationShortcut outputNavigationShortcutForEvent(const QKeyEvent *event) const;
		/**
		 * @brief Returns whether a key event is an output-navigation shortcut.
		 * @param event Key event to inspect.
		 * @return `true` when the shortcut should preempt Qt shortcuts.
		 */
		[[nodiscard]] bool                     hasOutputNavigationShortcut(const QKeyEvent *event) const;
		/**
		 * @brief Handles output-navigation shortcuts.
		 * @param event Key event to process.
		 * @return `true` when the shortcut is consumed.
		 */
		bool                                   handleOutputNavigationShortcut(QKeyEvent *event);
		/**
		 * @brief Tests a key event against a cached shortcut list.
		 * @param event Key event to inspect.
		 * @param shortcuts Cached shortcut list.
		 * @return `true` when the event matches one cached shortcut.
		 */
		[[nodiscard]] static bool eventMatchesCachedShortcut(const QKeyEvent           *event,
		                                                     const QList<QKeySequence> &shortcuts);
		/**
		 * @brief Returns true when miniwindow mouse capture is active.
		 * @return `true` when miniwindow mouse capture is active.
		 */
		[[nodiscard]] bool        isMiniWindowCaptureActive() const;
		/**
		 * @brief Returns whether the current miniwindow capture began with a drag handler.
		 * @return `true` while a constrained miniwindow drag gesture is active.
		 */
		[[nodiscard]] bool        isMiniWindowDragCaptureActive() const;
		/**
		 * @brief Returns the cached application-wide miniwindow scaler policy.
		 * @return `true` when absolute miniwindow scaling is disabled.
		 */
		[[nodiscard]] bool        isMiniWindowScalerDisabled() const;
		/**
		 * @brief Returns the miniwindow whose drag callback currently receives constrained geometry APIs.
		 * @return Drag-constraint target name, or an empty string outside a drag callback dispatch.
		 */
		[[nodiscard]] QString     geometryConstrainedMiniWindowName() const;
		/**
		 * @brief Returns true when last mouse position is known.
		 * @return `true` when last mouse position is available.
		 */
		[[nodiscard]] bool        hasLastMousePosition() const;
		/**
		 * @brief Returns cached last mouse position.
		 * @return Cached last mouse position.
		 */
		[[nodiscard]] QPoint      lastMousePosition() const;
		/**
		 * @brief Re-evaluates miniwindow hover state.
		 */
		void                      recheckMiniWindowHover();
		/**
		 * @brief Rechecks hover only when one newly added hotspot is under the stationary pointer.
		 * @param addedHotspots Exact hotspot instances added by the completed mutation batch.
		 */
		void recheckMiniWindowHoverForAddedHotspots(const MiniWindowHotspotInstanceMap &addedHotspots);
		/**
		 * @brief Returns true when scrollback split view is active.
		 * @return `true` when split view is active.
		 */
		[[nodiscard]] bool isScrollbackSplitActive() const;
		/**
		 * @brief Collapses split output view back to live-only output.
		 */
		void               collapseScrollbackSplitToLiveOutput();

	signals:
		/**
		 * @brief Emitted when user text should be sent.
		 * @param text Text to send.
		 */
		void sendText(const QString &text);
		/**
		 * @brief Emitted when hyperlink is activated.
		 * @param href Hyperlink target.
		 */
		void hyperlinkActivated(const QString &href);
		/**
		 * @brief Emitted when hyperlink hover/selection changes.
		 * @param href Hyperlink target.
		 */
		void hyperlinkHighlighted(const QString &href);
		/**
		 * @brief Emitted when output selection changes.
		 */
		void outputSelectionChanged();
		/**
		 * @brief Emitted when input selection changes.
		 */
		void inputSelectionChanged();
		/**
		 * @brief Emitted when output scroll position changes.
		 */
		void outputScrollChanged();
		/**
		 * @brief Reports a change to callback-visible command or view presentation state.
		 */
		void callbackCommandUiPresentationChanged();
		/**
		 * @brief Emitted when frozen state toggles.
		 * @param frozen New frozen state.
		 */
		void freezeStateChanged(bool frozen);

	protected:
		/**
		 * @brief Handles generic widget events, including live DPR changes.
		 * @param event Event payload.
		 * @return `true` when the event is consumed.
		 */
		bool event(QEvent *event) override;
		/**
		 * @brief Qt event handlers for size/show/mouse filtering.
		 * @param event Resize event payload.
		 */
		void resizeEvent(QResizeEvent *event) override;
		/**
		 * @brief Handles widget show lifecycle.
		 * @param event Show event payload.
		 */
		void showEvent(QShowEvent *event) override;
		/**
		 * @brief Handles mouse move events for output/miniwindows.
		 * @param event Mouse move event payload.
		 */
		void mouseMoveEvent(QMouseEvent *event) override;
		/**
		 * @brief Handles mouse release for output/miniwindows.
		 * @param event Mouse release event payload.
		 */
		void mouseReleaseEvent(QMouseEvent *event) override;

	public:
		/**
		 * @brief Filters child-widget events used by output/input stack.
		 * @param watched Object receiving the event.
		 * @param event Event payload.
		 * @return `true` when the event is consumed.
		 */
		bool eventFilter(QObject *watched, QEvent *event) override;

		friend class InputTextEdit;
		friend class WrapTextBrowser;
		friend class WorldOutputAccessible;
		/**
		 * @brief Extended editing/selection/output APIs used by runtime and widgets.
		 */
		void applyRuntimeSettings();
		/**
		 * @brief Applies runtime settings without rebuilding the existing output buffer.
		 */
		void applyRuntimeSettingsWithoutOutputRebuild();
		/**
		 * @brief Applies one runtime output-presentation mutation.
		 * @param mutation Runtime mutation to present.
		 */
		void applyOutputPresentationMutation(const WorldRuntime::OutputPresentationMutation &mutation);
		/**
		 * @brief Applies one bound numeric world option to view-local behavior.
		 * @param binding Option binding to apply.
		 * @param value Stored numeric option value.
		 */
		void applyNumericWorldOptionPresentation(WorldNumericOptionBinding binding, long long value);
		/**
		 * @brief Applies metadata-driven effects for one numeric world option.
		 * @param key Canonical numeric-option key.
		 * @param flags Authoritative numeric-option metadata flags.
		 * @param binding Binding already applied for the option.
		 */
		void applyNumericWorldOptionFlagsPresentation(const QString &key, int flags,
		                                              WorldNumericOptionBinding binding);
		/**
		 * @brief Applies metadata-driven effects for one alpha world option.
		 * @param key Canonical alpha-option key.
		 * @param flags Authoritative alpha-option metadata flags.
		 */
		void applyAlphaWorldOptionPresentation(const QString &key, int flags);
		/**
		 * @brief Adds command text to history buffer.
		 * @param text Command text to add.
		 */
		void addToHistory(const QString &text);
		/**
		 * @brief Returns whether output currently has a selection.
		 * @return `true` when output has a selection.
		 */
		[[nodiscard]] bool    hasOutputSelection() const;
		/**
		 * @brief Returns true when input editor has a selection.
		 * @return `true` when input has a selection.
		 */
		[[nodiscard]] bool    hasInputSelection() const;
		/**
		 * @brief Returns whether cursor is currently hovering a hyperlink anchor.
		 * @return `true` when output cursor is over a hyperlink anchor.
		 */
		[[nodiscard]] bool    hyperlinkHoverActive() const;
		/**
		 * @brief Returns selected output text.
		 * @return Selected output text.
		 */
		[[nodiscard]] QString outputSelectionText() const;
		/**
		 * @brief Returns selected input text.
		 * @return Selected input text.
		 */
		[[nodiscard]] QString inputSelectionText() const;
		/**
		 * @brief Returns output as plain text.
		 * @return Output plain text.
		 */
		[[nodiscard]] QString outputPlainText() const;
		/**
		 * @brief Returns output selected text with formatting rules applied.
		 * @return Formatted selected output text.
		 */
		[[nodiscard]] QString outputSelectedText() const;
		/**
		 * @brief Copies active selection to clipboard.
		 */
		void                  copySelection() const;
		/**
		 * @brief Copies active selection as HTML to clipboard.
		 */
		void                  copySelectionAsHtml() const;
		/**
		 * @brief Clears output buffer and line model.
		 */
		void                  clearOutputBuffer();
		/**
		 * @brief Returns word under output cursor.
		 * @return Word under current output cursor.
		 */
		[[nodiscard]] QString wordUnderCursor() const;
		/**
		 * @brief Sets delimiter sets for word selection/parsing.
		 * @param delimiters Primary word delimiters.
		 * @param doubleClickDelimiters Word delimiters used on double-click selection.
		 */
		void setWordDelimiters(const QString &delimiters, const QString &doubleClickDelimiters);
		/**
		 * @brief Changes whether Tab completion excludes leading symbol prefixes.
		 * @param enabled Exclude leading symbols when `true`.
		 */
		void setTabCompletionExcludesSymbolPrefix(bool enabled);
		/**
		 * @brief Changes whether Tab completion excludes trailing symbol suffixes from results.
		 * @param enabled Exclude trailing symbols when `true`.
		 */
		void setTabCompletionExcludesSymbolSuffix(bool enabled);
		/**
		 * @brief Sets smooth scrolling modes.
		 * @param smooth Enable smooth scrolling when `true`.
		 * @param smoother Enable smoother scrolling variant when `true`.
		 */
		void setSmoothScrolling(bool smooth, bool smoother);
		/**
		 * @brief Routes all typing to command window when enabled.
		 * @param enabled Route all typing to command window when `true`.
		 */
		void setAllTypingToCommandWindow(bool enabled);
		/**
		 * @brief Removes last history entry.
		 */
		void removeLastHistoryEntry();
		/**
		 * @brief Returns current input text.
		 * @return Current input text.
		 */
		[[nodiscard]] QString inputText() const;
		/**
		 * @brief Recalls command history by direction.
		 * @param direction Navigation direction.
		 */
		void                  recallHistory(int direction);
		/**
		 * @brief Recalls partial history matches by direction.
		 * @param direction Navigation direction.
		 */
		void                  recallPartialHistory(int direction);
		/**
		 * @brief Resets history recall cursor/state.
		 */
		void                  resetHistoryRecall();
		/**
		 * @brief Resets Tab-completion cycling state.
		 */
		void                  resetTabCompletionCycle();
		/**
		 * @brief Confirms replacing current typing with suggested text.
		 * @param replacement Replacement text candidate.
		 * @return `true` when replacement is approved.
		 */
		bool                  confirmReplaceTyping(const QString &replacement);
		/**
		 * @brief Executes macro by configured macro name.
		 * @param name Macro name.
		 * @return `true` when macro executes successfully.
		 */
		bool                  executeMacroByName(const QString &name);
		/**
		 * @brief Handles tab-completion key press.
		 * @return `true` when key press is consumed by completion.
		 */
		bool                  handleTabCompletionKeyPress();
		/**
		 * @brief Sets input text and optionally marks as changed.
		 * @param text Input text.
		 * @param markChanged Mark input as changed when `true`.
		 */
		void                  setInputText(const QString &text, bool markChanged = false);
		/**
		 * @brief Sets command selection range and returns applied end index.
		 * @param first Selection start index.
		 * @param last Selection end index.
		 * @return Applied selection end index.
		 */
		[[nodiscard]] int     setCommandSelection(int first, int last) const;
		/**
		 * @brief Sets command window height and returns applied value.
		 * @param height Requested command window height.
		 * @return Applied command window height.
		 */
		[[nodiscard]] int     setCommandWindowHeight(int height) const;
		/**
		 * @brief Applies world cursor style code.
		 * @param cursorCode Cursor style code.
		 */
		void                  setWorldCursor(int cursorCode);
		/**
		 * @brief Recomputes output wrap margin.
		 */
		void                  updateWrapMargin();
		/**
		 * @brief Synchronizes miniwindow layout state required by callback-visible output geometry.
		 */
		void                  synchronizeCallbackMiniWindowLayout();
		/**
		 * @brief Recomputes and caches the right-side miniwindow reservation when its inputs changed.
		 * @param effectiveRect Current unreserved output text rectangle.
		 * @return `true` when the cached reservation changed.
		 */
		bool                  synchronizeWrapMarginReservation(const QRect &effectiveRect);
		/**
		 * @brief Recomputes input wrapping mode/width.
		 */
		void                  updateInputWrap() const;
		/**
		 * @brief Recomputes input widget height.
		 */
		void                  updateInputHeight() const;
		/**
		 * @brief Completes a word in one line.
		 * @param startColumn Completion start column.
		 * @param endColumn Completion end column.
		 * @param targetWordLower Lowercased target word.
		 * @param line Source line text.
		 * @param insertSpace Insert trailing space after completion when `true`.
		 * @param appliedCompletion Receives inserted completion token when non-null.
		 * @param skipCanonicalCompletions Canonical completion tokens to skip when non-null.
		 * @return `true` when completion changed the line.
		 */
		bool tabCompleteOneLine(int startColumn, int endColumn, const QString &targetWordLower,
		                        const QString &line, bool insertSpace, QString *appliedCompletion,
		                        const QSet<QString> *skipCanonicalCompletions);
		/**
		 * @brief Applies default command-input height policy.
		 * @param setSplitterSizes Apply splitter sizing when `true`.
		 */
		void applyDefaultInputHeight(bool setSplitterSizes);
		/**
		 * @brief Selects output range on a single line.
		 * @param zeroBasedLine Zero-based output line index.
		 * @param startColumn Selection start column.
		 * @param endColumn Selection end column.
		 */
		void selectOutputRange(int zeroBasedLine, int startColumn, int endColumn) const;
		/**
		 * @brief Sets output selection range across lines/columns.
		 * @param startLine Selection start line.
		 * @param endLine Selection end line.
		 * @param startColumn Selection start column.
		 * @param endColumn Selection end column.
		 */
		void setOutputSelection(int startLine, int endLine, int startColumn, int endColumn) const;
		/**
		 * @brief Sets output scroll position.
		 * @param position Target scroll position.
		 * @param visible Ensure position remains visible when `true`.
		 * @return Applied scroll position.
		 */
		int  setOutputScroll(int position, bool visible);
		/**
		 * @brief Synchronizes pending presentation and scroll geometry before handling a scroll request.
		 * @return Current output scroll position after pending layout and tail-follow work.
		 */
		[[nodiscard]] int   synchronizePendingOutputScrollPosition();
		/**
		 * @brief Applies a queued command-input wrap and height update immediately.
		 *
		 * Geometry snapshots use this to observe the output client area produced by the latest command text.
		 */
		void                synchronizePendingInputViewportLayout();
		/**
		 * @brief Returns output selection start line.
		 * @return Output selection start line.
		 */
		[[nodiscard]] int   outputSelectionStartLine() const;
		/**
		 * @brief Returns output selection end line.
		 * @return Output selection end line.
		 */
		[[nodiscard]] int   outputSelectionEndLine() const;
		/**
		 * @brief Returns output selection start column.
		 * @return Output selection start column.
		 */
		[[nodiscard]] int   outputSelectionStartColumn() const;
		/**
		 * @brief Returns output selection end column.
		 * @return Output selection end column.
		 */
		[[nodiscard]] int   outputSelectionEndColumn() const;
		/**
		 * @brief Returns output client height in pixels.
		 * @return Output client height in pixels.
		 */
		[[nodiscard]] int   outputClientHeight() const;
		/**
		 * @brief Returns output client width in pixels.
		 * @return Output client width in pixels.
		 */
		[[nodiscard]] int   outputClientWidth() const;
		/**
		 * @brief Returns effective output font.
		 * @return Effective output font.
		 */
		[[nodiscard]] QFont outputFont() const;
		/**
		 * @brief Returns the terminal dimensions represented by the effective output text rectangle.
		 * @return NAWS columns and rows, or an empty size when output geometry is not measurable.
		 */
		[[nodiscard]] QSize nawsWindowSize() const;
		/**
		 * @brief Appends output text with internal routing flags.
		 * @param text Text payload.
		 * @param newLine Append newline when `true`.
		 * @param recordLine Store line in buffer when `true`.
		 * @param flags Line flags.
		 * @param spans Style spans aligned to `text`.
		 */
		void          appendOutputTextInternal(const QString &text, bool newLine, bool recordLine, int flags,
		                                       const QVector<WorldRuntime::StyleSpan> &spans = {});
		/**
		 * @brief Parses color string/value into QColor.
		 * @param value Color value string.
		 * @return Parsed color value.
		 */
		static QColor parseColor(const QString &value);
		/**
		 * @brief Returns runtime attribute keys that affect world-view rendering/behavior.
		 * @return Set of world-view-relevant runtime attribute keys.
		 */
		[[nodiscard]] static const QSet<QString> &runtimeSettingsAttributeKeys();
		/**
		 * @brief Returns multiline runtime attribute keys that affect world-view behavior.
		 * @return Set of world-view-relevant multiline runtime attribute keys.
		 */
		[[nodiscard]] static const QSet<QString> &runtimeSettingsMultilineAttributeKeys();
		/**
		 * @brief Compares runtime attribute values using world-view semantic equivalence.
		 * @param key Runtime attribute key.
		 * @param before Value before edit.
		 * @param after Value after edit.
		 * @return `true` when values are equivalent for world-view behavior.
		 */
		[[nodiscard]] static bool runtimeSettingValuesEquivalent(const QString &key, const QString &before,
		                                                         const QString &after);
		/**
		 * @brief Compares multiline runtime attribute values for world-view behavior.
		 * @param key Multiline runtime attribute key.
		 * @param before Value before edit.
		 * @param after Value after edit.
		 * @return `true` when values are equivalent for world-view behavior.
		 */
		[[nodiscard]] static bool runtimeMultilineSettingValuesEquivalent(const QString &key,
		                                                                  const QString &before,
		                                                                  const QString &after);
		/**
		 * @brief Returns semantically changed runtime attribute keys for world-view behavior.
		 * @param before Runtime attributes before change.
		 * @param after Runtime attributes after change.
		 * @return Set of changed runtime attribute keys.
		 */
		[[nodiscard]] static QSet<QString>
		changedRuntimeSettingsAttributeKeys(const QMap<QString, QString> &before,
		                                    const QMap<QString, QString> &after);
		/**
		 * @brief Returns semantically changed runtime multiline keys for world-view behavior.
		 * @param beforeMultiline Multiline runtime attributes before change.
		 * @param afterMultiline Multiline runtime attributes after change.
		 * @param beforeAttributes Runtime attributes before change.
		 * @param afterAttributes Runtime attributes after change.
		 * @return Set of changed multiline runtime keys.
		 */
		[[nodiscard]] static QSet<QString> changedRuntimeSettingsMultilineAttributeKeys(
		    const QMap<QString, QString> &beforeMultiline, const QMap<QString, QString> &afterMultiline,
		    const QMap<QString, QString> &beforeAttributes, const QMap<QString, QString> &afterAttributes);
		/**
		 * @brief Returns whether changed runtime settings require rebuilding existing output.
		 * @param changedAttributeKeys Semantically changed runtime attribute keys.
		 * @param changedMultilineKeys Semantically changed multiline runtime keys.
		 * @return `true` when full output rebuild is required.
		 */
		[[nodiscard]] static bool runtimeSettingsNeedFullRebuild(const QSet<QString> &changedAttributeKeys,
		                                                         const QSet<QString> &changedMultilineKeys);
		/**
		 * @brief Returns runtime attribute keys whose effective changes require output rebuild.
		 * @return Set of runtime attribute keys requiring full output rebuild.
		 */
		[[nodiscard]] static const QSet<QString> &runtimeSettingsRebuildAttributeKeys();
		/**
		 * @brief Returns multiline runtime attribute keys whose changes require output rebuild.
		 * @return Set of multiline runtime attribute keys requiring full output rebuild.
		 */
		[[nodiscard]] static const QSet<QString> &runtimeSettingsRebuildMultilineAttributeKeys();
		/**
		 * @brief Maps legacy font-weight value to Qt weight.
		 * @param weight Legacy font-weight value.
		 * @return Corresponding Qt font weight.
		 */
		static QFont::Weight                      mapFontWeight(int weight);
		/**
		 * @brief Returns output scrollbar position.
		 * @return Output scrollbar position.
		 */
		[[nodiscard]] int                         outputScrollPosition() const;
		/**
		 * @brief Returns true when output scrollbar is visible.
		 * @return `true` when output scrollbar is visible.
		 */
		[[nodiscard]] bool                        outputScrollBarVisible() const;
		/**
		 * @brief Returns desired output scrollbar visibility setting.
		 * @return Desired output scrollbar visibility setting.
		 */
		[[nodiscard]] bool                        outputScrollBarWanted() const;
		/**
		 * @brief Returns output text layout rectangle.
		 * @return Output text layout rectangle.
		 */
		[[nodiscard]] QRect                       outputTextRectangle() const;
		/**
		 * @brief Returns unreserved output text layout rectangle.
		 * @return Output text rectangle before right-reservation adjustments.
		 */
		[[nodiscard]] QRect                       outputTextRectangleUnreserved() const;
		/**
		 * @brief Returns legacy-visible output text viewport rectangle.
		 * @return Primary output viewport rectangle in output-stack coordinates.
		 */
		[[nodiscard]] QRect                       outputTextViewportRectangle() const;
		/**
		 * @brief Returns unreserved legacy-visible output text viewport rectangle.
		 * @return Primary output viewport rectangle before right-reservation adjustments.
		 */
		[[nodiscard]] QRect                       outputTextViewportRectangleUnreserved() const;

	private:
		/**
		 * @brief Connects this view to the shared presentation state of its runtime.
		 */
		void                     connectRuntimePresentation();
		/**
		 * @brief Disconnects every shared runtime-presentation subscription.
		 */
		void                     disconnectRuntimePresentation();
		/**
		 * @brief Cancels queued miniwindow presentation work belonging to the previous view mode or runtime.
		 */
		void                     resetMiniWindowPresentationUpdateState();
		/**
		 * @brief Restores the current shared partial presentation after attach or unfreeze.
		 */
		void                     synchronizeRuntimePartialOutputPresentation();
		/**
		 * @brief Applies widget consequences of changed shared global view settings.
		 */
		void                     applySharedGlobalViewSettings();
		/**
		 * @brief Switches this view to an explicit local settings override.
		 * @return Mutable local settings used by compatibility setters and isolated tests.
		 */
		WorldViewGlobalSettings &ensureLocalGlobalViewSettings();
		friend class WorldOutputCanvas;
		friend class WorldRuntime;
		friend class ::tst_WorldView_Basic;
		friend class ::tst_WorldRuntime_PluginLifecycle;
		friend class ::tst_WorldObserverLifecycle;
		enum class CommandReplacementContext
		{
			General,
			PartialHistoryRecall,
		};
		using NativeOutputRenderLine     = WorldOutputRenderModel::RenderLine;
		using NativeOutputRenderLines    = WorldOutputRenderModel::RenderLines;
		using NativeRenderCacheDeltaKind = WorldOutputRenderModel::DeltaKind;
		using NativeRenderCacheSource    = WorldOutputRenderModel::Source;
		using NativeRenderCacheDelta     = WorldOutputRenderModel::Delta;
		enum class AccessibleOutputReviewTargetKind
		{
			None,
			SplitTopPane,
			Selection,
			Transient,
		};
		enum class AccessibleOutputReviewSpeechTarget
		{
			None,
			QtAccessibility,
			MushReader,
		};
		/** @brief Keyboard review actions in shortcut cache order. */
		enum class OutputReviewAction
		{
			PreviousLine,
			NextLine,
			PreviousWord,
			NextWord,
			LineStart,
			LineEnd,
			Live,
			Count,
		};
		/** @brief Resolved bindings for one output review action. */
		struct OutputReviewBindings
		{
				QList<QKeySequence> shortcuts;
				bool                userConfigured{false};
		};
		/**
		 * @brief Resolves the output review action for a key in the current world.
		 * @param event Key event to match.
		 * @return Matching review action, or no action.
		 */
		[[nodiscard]] std::optional<OutputReviewAction> outputReviewAction(const QKeyEvent *event) const;
		/**
		 * @brief Handles an output review shortcut without moving command focus.
		 * @param event Key event to handle.
		 * @return Whether an output review binding consumed the event.
		 */
		bool                                            handleOutputReviewShortcut(QKeyEvent *event) const;
		/**
		 * @brief One pending accessible text event expressed against the preceding document state.
		 */
		struct PendingAccessibleOutputTextEdit
		{
				int     position{0};
				QString removedText;
				QString insertedText;
				bool    emitTextEvent{true};
				bool    announce{false};
		};

		/**
		 * @brief Miniwindow rendering/input hit-testing and output view internals.
		 * @param painter Painter used for miniwindow rendering.
		 * @param underneath Render underneath layer when `true`; overlay otherwise.
		 * @param updateRegion Dirty region in output-stack coordinates.
		 */
		void paintMiniWindows(class QPainter *painter, bool underneath, const QRegion &updateRegion) const;
		/**
		 * @brief Retires miniwindow damage reconstructed by native canvas composition.
		 * @param underneath Consume the underneath layer when `true`; overlay otherwise.
		 * @param paintedRegion Canvas region whose composition has completed.
		 */
		void miniWindowLayerPainted(bool underneath, const QRegion &paintedRegion) const;
		/**
		 * @brief Paints native output background behind text.
		 * @param painter Painter used for native output rendering.
		 * @param updateRegion Dirty region in output-stack coordinates.
		 */
		void paintNativeOutputBackground(class QPainter *painter, const QRegion &updateRegion) const;
		/**
		 * @brief Computes static TextRectangle pixels inside a region that must not be scroll-blitted.
		 * @param bounds Region affected by the native output scroll operation.
		 * @return Compatibility-frame pixels in output-stack coordinates.
		 */
		[[nodiscard]] QRegion textRectangleCompatibilityRegionWithin(const QRect &bounds) const;
		/**
		 * @brief Computes output pixels affected by a TextRectangle settings change.
		 * @param previousSettings Settings that were active before the change.
		 * @param currentSettings Newly active settings.
		 * @return Dirty region in output-stack coordinates.
		 */
		[[nodiscard]] QRegion
		     textRectangleChangeDirtyRegion(const WorldRuntime::TextRectangleSettings &previousSettings,
			                                const WorldRuntime::TextRectangleSettings &currentSettings) const;
		/**
		 * @brief Confirms replacing current typing for a specific replacement context.
		 * @param replacement Replacement text candidate.
		 * @param context Source of the replacement operation.
		 * @return `true` when replacement is approved.
		 */
		bool confirmReplaceTyping(const QString &replacement, CommandReplacementContext context);
		/**
		 * @brief Invalidates pixels affected by a TextRectangle settings change.
		 * @param previousSettings Settings that were active before the change.
		 * @param currentSettings Newly active settings.
		 */
		void invalidateTextRectangleChange(const WorldRuntime::TextRectangleSettings &previousSettings,
		                                   const WorldRuntime::TextRectangleSettings &currentSettings) const;
		/**
		 * @brief Begins a runtime-owned output presentation mutation batch.
		 */
		void beginRuntimeOutputMutationBatch(bool suppressDrawNotifications);
		/**
		 * @brief Ends a runtime-owned output presentation mutation batch.
		 */
		void endRuntimeOutputMutationBatch();
		/**
		 * @brief Tracks entry to and exit from an OnPluginDrawOutputWindow callback.
		 * @param active Whether the callback is currently executing.
		 */
		void setDrawOutputWindowCallbackActive(bool active);
		/**
		 * @brief Clears draw-callback notification state when changing runtime bindings.
		 */
		void resetDrawOutputWindowNotificationState();
		/**
		 * @brief Enables primary-only command and scripted output interactions.
		 *
		 * Observer presentations keep only passive buffer selection and navigation.
		 */
		void setCommandInteractionEnabled(bool enabled);
		/**
		 * @brief Replays one coalesced viewport notification when suppression has ended.
		 */
		void replayPendingDrawOutputWindowNotification();
		/**
		 * @brief Applies runtime settings with policy-driven rebuild and split-ratio selection.
		 * @param allowRebuild `true` to run semantic rebuild policy, `false` to force no rebuild.
		 */
		void applyRuntimeSettingsWithPolicy(bool allowRebuild);
		/**
		 * @brief Applies runtime settings selected by the current refresh policy.
		 * @param rebuildOutput Whether existing buffered output must be rebuilt.
		 * @param refreshSplitRatio Whether to replace the current split ratio from committed world state.
		 */
		void applyRuntimeSettingsImpl(bool rebuildOutput, bool refreshSplitRatio);
		/**
		 * @brief Applies the command-history limit and invalidates positions when entries are trimmed.
		 * @param limit Maximum retained history entries, or zero to disable additions without trimming.
		 */
		void applyHistoryLimit(int limit);
		/**
		 * @brief Clears indices tied to the current command-history contents without changing typed-input state.
		 */
		void resetHistoryTraversal();
		/**
		 * @brief Applies only the output font settings from the bound runtime.
		 */
		void applyOutputFontRuntimeSettings() const;
		/**
		 * @brief Applies only the input font settings from the bound runtime.
		 */
		void applyInputFontRuntimeSettings() const;
		/**
		 * @brief Applies only output wrapping presentation from the bound runtime.
		 */
		void applyOutputWrapRuntimeSettings();
		/**
		 * @brief Applies presentation consequences of an effective NAWS negotiation transition.
		 */
		void applyNawsNegotiationPresentation();
		/**
		 * @brief Applies only the input palette settings from the bound runtime.
		 */
		void applyInputPaletteRuntimeSettings() const;
		/**
		 * @brief Reapplies the configured tooltip start delay to a pending tooltip.
		 */
		void applyTooltipStartTimeRuntimeSetting();
		/**
		 * @brief Reapplies the configured visible duration to the active tooltip.
		 */
		void applyTooltipVisibleTimeRuntimeSetting();
		/**
		 * @brief Clears cached runtime-settings snapshot state.
		 */
		void resetRuntimeSettingsSnapshot();
		/**
		 * @brief Stops any in-progress incremental hyperlink style refresh.
		 */
		static void       stopIncrementalHyperlinkRestyle();
		/**
		 * @brief Synchronizes text suppression on output browsers when native canvas is visible.
		 */
		void              syncOutputTextVisibilityForNativeCanvas() const;
		/**
		 * @brief Handles mouse wheel scrolling over output.
		 * @param event Wheel event payload.
		 */
		void              handleOutputWheel(const QWheelEvent *event);
		/**
		 * @brief Returns output-scrollbar units corresponding to one rendered text line.
		 */
		[[nodiscard]] int outputScrollUnitsPerLine() const;
		/**
		 * @brief Returns the split top pane seam scroll value for a full output scrollbar maximum.
		 * @param fullMaximum Full-buffer output scrollbar maximum.
		 * @return Effective bottom value for the split top pane while the live pane owns the tail.
		 */
		[[nodiscard]] int nativeSplitTopScrollSeamValue(int fullMaximum) const;
		/**
		 * @brief Synchronizes output scrollbar single-step values to line-height units.
		 */
		void              syncOutputScrollSingleStep() const;
		/**
		 * @brief Synchronizes native layout metadata after a layout-affecting presentation change.
		 */
		void              synchronizeNativeOutputLayoutForPresentationChange() const;
		struct NativeOutputScrollState;
		/**
		 * @brief Returns logical native scroll state for an output pane.
		 * @param view Output pane whose state is requested.
		 * @return Mutable logical state, or `nullptr` for an unrelated widget.
		 */
		[[nodiscard]] NativeOutputScrollState *
		nativeOutputScrollStateForView(const WrapTextBrowser *view) const;
		/**
		 * @brief Seeds a pane's logical scroll state from its widget when needed.
		 * @param view Output pane to inspect.
		 * @return Current logical state, or a default state for an unrelated widget.
		 */
		[[nodiscard]] NativeOutputScrollState nativeOutputScrollState(const WrapTextBrowser *view) const;
		/**
		 * @brief Applies current logical scrollbar state to physical widgets.
		 */
		void                                  applyNativeOutputScrollPresentation() const;
		/**
		 * @brief Synchronizes output scrollbars from current native layout metrics.
		 * @param lines Current native render lines.
		 * @param allowLayoutBuild Build/rebuild native layout cache when metrics are stale.
		 */
		void syncNativeOutputScrollBarsFromLayout(const NativeOutputRenderLines &lines,
		                                          bool allowLayoutBuild = true) const;
		/**
		 * @brief Requests a repaint for the native output canvas.
		 */
		void requestNativeOutputRepaint() const;
		void requestNativeOutputRepaint(const QRect &rect) const;
		/**
		 * @brief Requests an exact, potentially non-rectangular native-output repaint.
		 * @param region Canvas region to invalidate.
		 */
		void requestNativeOutputRepaintRegion(const QRegion &region) const;
		/**
		 * @brief Synchronizes scroll geometry and submits coalesced visible native-output damage.
		 */
		void flushQueuedNativeOutputRepaint() const;
		/**
		 * @brief Requests a minimal tail repaint for append/partial-output updates.
		 */
		void requestNativeOutputTailRepaint() const;
		struct NativeOutputPanePaintState;
		struct NativeOutputSelectionState;
		/**
		 * @brief Calculates the visible dirty rectangle for the latest native render-cache delta.
		 * @param lines Current native render lines.
		 * @param repaintRect Output canvas-local dirty rectangle. May be empty when the delta is off-screen.
		 * @return `true` when the latest delta could be mapped safely, `false` when a full repaint is required.
		 */
		[[nodiscard]] bool  nativeOutputDeltaRepaintRect(const NativeOutputRenderLines &lines,
		                                                 QRect                         &repaintRect) const;
		/**
		 * @brief Returns the union of visible native output text panes.
		 * @return Canvas-local visible text-pane repaint rectangle.
		 */
		[[nodiscard]] QRect nativeOutputVisiblePaneRepaintRect() const;
		/**
		 * @brief Requests a minimal follow-tail repaint when native output can reuse painted pixels.
		 * @param lines Render lines already synchronized by the caller.
		 * @return `true` when the repaint request was handled without a full visible-pane repaint.
		 */
		[[nodiscard]] bool
		     requestNativeOutputScrollAwarePresentationRepaint(const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Requests repaint after native runtime presentation synchronization.
		 * @param repaintVisiblePanes Repaint full visible text panes instead of latest delta.
		 */
		void requestNativeOutputPresentationRepaint(bool repaintVisiblePanes) const;
		/**
		 * @brief Requests repaint after native runtime presentation synchronization.
		 * @param repaintVisiblePanes Repaint full visible text panes instead of latest delta.
		 * @param lines Render lines already synchronized by the caller.
		 */
		void requestNativeOutputPresentationRepaint(bool                           repaintVisiblePanes,
		                                            const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Clears accessibility state tied to the current native render-model identity.
		 */
		void resetAccessibleOutputStateForRenderModelChange() const;
		/**
		 * @brief Ensures the numeric accessible offset index matches the current render revision.
		 * @param lines Current native render lines.
		 */
		void ensureAccessibleOutputLineIndex(const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Returns accessible text directly from the authoritative render lines.
		 * @param lines Current native render lines.
		 * @param startOffset Inclusive accessible offset.
		 * @param endOffset Exclusive accessible offset.
		 * @return Requested newline-joined text range.
		 */
		[[nodiscard]] QString accessibleOutputText(const NativeOutputRenderLines &lines, int startOffset,
		                                           int endOffset) const;
		/**
		 * @brief Applies one render delta to the numeric accessible index and pending event journal.
		 * @param delta Synchronously consumed render delta.
		 */
		void                  consumeAccessibleOutputTextDelta(const NativeRenderCacheDelta &delta) const;
		/**
		 * @brief Primes the accessible text length without emitting backlog events.
		 */
		void                  primeAccessibleOutputTextState() const;
		/**
		 * @brief Emits primary-view live accessibility notifications and advances observer baselines silently.
		 * @param lines Native render lines after presentation synchronization.
		 */
		void                  notifyAccessibleOutputPresented(const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Returns the output pane used for accessibility text geometry.
		 * @return Scrollback review pane while reviewing, otherwise the active output pane.
		 */
		[[nodiscard]] WrapTextBrowser                   *accessibleOutputTargetView() const;
		/**
		 * @brief Returns whether Qt accessibility speech events may be emitted for output review.
		 * @return `true` when Qt accessibility speech events are enabled for this view.
		 */
		[[nodiscard]] bool                               qtAccessibilityOutputSpeechEnabled() const;
		/**
		 * @brief Resolves the current output-review speech and event target.
		 * @return The review speech owner, or `None` when speech is muted.
		 */
		[[nodiscard]] AccessibleOutputReviewSpeechTarget accessibleOutputReviewSpeechTarget() const;
		/**
		 * @brief Returns whether output cursor and selection accessibility events may be emitted.
		 * @return `true` when the current review target allows events.
		 */
		[[nodiscard]] bool                               accessibleOutputCursorEventsEnabled() const;
		/**
		 * @brief Returns whether output cursor and selection accessibility events may be emitted.
		 * @param speechTarget Resolved speech target, or `None` for caret movement without speech.
		 * @return `true` when @p speechTarget allows events.
		 */
		[[nodiscard]] static bool
		accessibleOutputCursorEventsEnabled(AccessibleOutputReviewSpeechTarget speechTarget);
		/**
		 * @brief Returns the accessible caret offset for the world output.
		 * @return Review caret offset while scrollback review is active, otherwise EOF.
		 */
		[[nodiscard]] int accessibleOutputCursorPosition() const;
		/**
		 * @brief Updates the accessible review caret from the top scrollback pane.
		 * @param forceNotify Emit review speech/accessibility even when the caret offset is unchanged.
		 */
		void              updateAccessibleOutputReviewCursor(bool forceNotify = false) const;
		/**
		 * @brief Clears scrollback review mode for accessibility.
		 */
		void              clearAccessibleOutputReviewCursor() const;
		/**
		 * @brief Moves the accessible review caret to a requested text offset.
		 * @param cursorOffset Accessible text offset requested by assistive technology.
		 */
		void              setAccessibleOutputCursorPosition(int cursorOffset) const;
		/**
		 * @brief Emits a text-caret accessibility event when assistive technology is active.
		 * @param cursorOffset Accessible text cursor offset.
		 */
		void              notifyAccessibleOutputCaretMoved(int cursorOffset) const;
		/**
		 * @brief Emits a collapsed text-selection accessibility event after native output selection clears.
		 */
		void              notifyAccessibleOutputSelectionCleared() const;
		/**
		 * @brief Emits review/search speech and accessible events for a resolved output target.
		 * @param cursorOffset Accessible text cursor offset.
		 * @param announcement Text to speak for the review target.
		 * @param speechTarget Resolved review speech/event target.
		 * @param selectionStart Accessible selection start offset, or `-1` when unchanged.
		 * @param selectionEnd Accessible selection end offset, or `-1` when unchanged.
		 */
		void notifyAccessibleOutputReviewTarget(int cursorOffset, const QString &announcement,
		                                        AccessibleOutputReviewSpeechTarget speechTarget,
		                                        int selectionStart = -1, int selectionEnd = -1) const;
		/**
		 * @brief Reports a viewport or search review range when the keyboard caret is inactive.
		 * @param lines Native render lines.
		 * @param lineIndex Zero-based render line that should be spoken.
		 * @param cursorOffset Accessible cursor offset.
		 * @param selectionStart Accessible selection start offset.
		 * @param selectionEnd Accessible selection end offset.
		 * @param targetKind Review target lifetime semantics.
		 */
		void notifyAccessibleOutputReviewRangeTarget(const NativeOutputRenderLines &lines, int lineIndex,
		                                             int cursorOffset, int selectionStart, int selectionEnd,
		                                             AccessibleOutputReviewTargetKind targetKind) const;
		/**
		 * @brief Emits review/search speech and accessible events for a selected output line range.
		 * @param lines Native render lines.
		 * @param lineIndex Zero-based selected render line.
		 * @param startColumn Zero-based selected start column.
		 * @param endColumn Zero-based selected end column.
		 */
		void notifyAccessibleOutputSelectionReviewTarget(const NativeOutputRenderLines &lines, int lineIndex,
		                                                 int startColumn, int endColumn) const;
		/**
		 * @brief Clears stale selection-driven review cursor state after native output selection ends.
		 */
		void clearAccessibleOutputSelectionReviewState() const;
		/**
		 * @brief Calculates the accessible text offset of the first top-pane review line.
		 * @return Accessible offset for the top scrollback pane, or EOF when unavailable.
		 */
		[[nodiscard]] int accessibleOutputReviewCursorPositionForTopPane() const;
		/**
		 * @brief Calculates the render-line index of the first top-pane review line.
		 * @param lines Native render lines.
		 * @return Zero-based render-line index, or `-1` when unavailable.
		 */
		[[nodiscard]] int
		accessibleOutputReviewLineIndexForTopPane(const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Calculates the first readable render-line index for an output review pane.
		 * @param view Output pane used for review.
		 * @param lines Native render lines.
		 * @return Zero-based render-line index, or `-1` when unavailable.
		 */
		[[nodiscard]] int accessibleOutputReviewLineIndexForPane(const WrapTextBrowser         *view,
		                                                         const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Returns the accessible text offset for a render line.
		 * @param lines Native render lines.
		 * @param lineIndex Zero-based render line index.
		 * @return Linear accessible text offset.
		 */
		[[nodiscard]] int accessibleOutputOffsetForLine(const NativeOutputRenderLines &lines,
		                                                int                            lineIndex) const;
		/**
		 * @brief Returns current accessible text character count without constructing full text.
		 * @param lines Native render lines.
		 * @return Accessible text character count.
		 */
		[[nodiscard]] int accessibleOutputCharacterCount(const NativeOutputRenderLines &lines) const;
		[[nodiscard]] QRect nativeOutputPaneRect(const WrapTextBrowser *view) const;
		/**
		 * @brief Returns the visible native output area to repaint when selection geometry is unavailable.
		 * @param sourceView Selection source view to include when it has geometry.
		 * @return Canvas-local repaint rectangle for selection changes.
		 */
		[[nodiscard]] QRect nativeOutputSelectionFallbackRepaintRect(const WrapTextBrowser *sourceView) const;
		/**
		 * @brief Returns visible line bands affected by a native output selection.
		 * @param selection Selection state to map to visible pane repaint bands.
		 * @return Canvas-local repaint rectangle for visible selection changes.
		 */
		[[nodiscard]] QRect
		nativeOutputSelectionRepaintRect(const NativeOutputSelectionState &selection) const;
		/**
		 * @brief Returns mutable paint state for a native output pane.
		 * @param view Output pane view.
		 * @return Paint state for @p view, or `nullptr` when the view is not native output.
		 */
		[[nodiscard]] NativeOutputPanePaintState                    *
		nativeOutputPanePaintStateForView(const WrapTextBrowser *view) const;
		/**
		 * @brief Captures current pane geometry and visible-line anchors without changing durable paint state.
		 * @param state Destination state.
		 * @param paneRect Full pane rectangle in canvas coordinates.
		 * @param scrollY Current vertical scroll position.
		 * @param scrollMax Current vertical scrollbar maximum.
		 * @param lines Native render lines for the pane.
		 * @return `true` when a complete state was captured.
		 */
		[[nodiscard]] bool captureNativeOutputPanePaintState(NativeOutputPanePaintState &state,
		                                                     const QRect &paneRect, int scrollY,
		                                                     int                            scrollMax,
		                                                     const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Records visible native output line anchors from the current layout.
		 * @param view Output pane view.
		 * @param paneRect Full pane rectangle in canvas coordinates.
		 * @param scrollY Current vertical scroll position.
		 * @param scrollMax Current vertical scrollbar maximum.
		 * @param lines Native render lines for the pane.
		 */
		void refreshNativeOutputPanePaintStateFromLayout(const WrapTextBrowser *view, const QRect &paneRect,
		                                                 int scrollY, int scrollMax,
		                                                 const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Records native output pane geometry after painting.
		 * @param view Output pane view.
		 * @param paneRect Full pane rectangle in canvas coordinates.
		 * @param paintedRegion Painted region in canvas coordinates.
		 * @param scrollY Current vertical scroll position.
		 * @param scrollMax Current vertical scrollbar maximum.
		 * @param lines Native render lines painted for the pane.
		 */
		void updateNativeOutputPanePaintState(const WrapTextBrowser *view, const QRect &paneRect,
		                                      const QRegion &paintedRegion, int scrollY, int scrollMax,
		                                      const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Accumulates compatible render changes from this view's last reusable canvas state.
		 * @param delta Committed render change consumed synchronously by this view.
		 */
		void accumulateNativeOutputScrollChanges(const NativeRenderCacheDelta &delta) const;
		/**
		 * @brief Discards scroll-copy damage and invalidates its reusable canvas baseline.
		 */
		void clearNativeOutputScrollBlitState() const;
		/**
		 * @brief Confirms painted portions of a pending native-output scroll-copy transaction.
		 * @param paintedRegion Canvas region painted by the current paint event.
		 */
		void completeNativeOutputScrollBlitPaint(const QRegion &paintedRegion) const;
		[[nodiscard]] bool nativeServerSideWrapActive() const;
		[[nodiscard]] int  nativeWrapWidthPixels(int viewportWidth, bool wrapEnabled) const;
		[[nodiscard]] int  nativeLocalWrapWidthPixels(int viewportWidth, bool wrapEnabled) const;
		/**
		 * @brief Composes visible background, miniwindows, and output on the native canvas.
		 * @param painter Painter bound to native canvas.
		 * @param updateRegion Dirty region from paint event.
		 */
		void               paintNativeOutputCanvas(QPainter *painter, const QRegion &updateRegion) const;
		/**
		 * @brief Paints background, underneath miniwindows, and text through the visible base region.
		 * @param painter Destination painter.
		 * @param updateRegion Visible base damage in output-stack coordinates.
		 */
		void               paintNativeOutputTextCanvas(QPainter *painter, const QRegion &updateRegion) const;
		void paintTextRectangleCompatibilityFrame(QPainter *painter, const QRegion &updateRegion) const;
		/**
		 * @brief Returns the final-layout ranges whose content or initial height changed for a render delta.
		 * @param delta Normalized native render cache delta to inspect.
		 * @return Sorted, merged half-open ranges in the delta's final layout topology.
		 */
		[[nodiscard]] static QVector<QPair<int, int>>
		            nativeLayoutDirtyRangesForDelta(const NativeRenderCacheDelta &delta);
		/**
		 * @brief Sorts and merges overlapping or adjacent half-open layout ranges.
		 * @param ranges Ranges to normalize in place.
		 */
		static void mergeNativeLayoutRanges(QVector<QPair<int, int>> &ranges);
		/**
		 * @brief Replaces aligned native layout slot and height topology in one bulk mutation.
		 * @param first First layout index to replace.
		 * @param removeCount Number of existing entries to remove.
		 * @param insertCount Number of default entries to insert.
		 * @param defaultVisualRows Initial visual-row count assigned to inserted entries.
		 * @return `true` when both topology containers remain aligned at the expected size.
		 */
		bool        replaceNativeLayoutTopology(int first, int removeCount, int insertCount,
		                                        int defaultVisualRows = 1) const;
		/**
		 * @brief Advances cached native layout topology immediately with one render-cache mutation.
		 * @param delta Render-cache delta whose source revision matches the current layout topology.
		 * @return `true` when topology and approximate layout metadata advance exactly to the delta revision.
		 */
		bool        advanceNativeLayoutTopologyForDelta(const NativeRenderCacheDelta &delta) const;
		/**
		 * @brief Deferred split-pane head-trim adjustment computed from pre-mutation layout state.
		 */
		struct NativeSplitTopHeadTrimAdjustment
		{
				bool    valid{false};
				quint64 revision{0};
				int     pixels{0};
				int     lines{0};
		};
		/**
		 * @brief Stable source anchor retained while a reviewed viewport's layout topology changes.
		 */
		struct NativeViewportAnchor
		{
				int     lineIndex{-1};
				quint64 runtimeLineKey{0};
				qint64  runtimeLineNumber{0};
				qreal   viewportTop{0.0};
				quint64 revision{0};
				int     sourceScroll{0};
				bool    layoutPrepared{false};
				bool    valid{false};
		};
		/**
		 * @brief Last fully trusted native-output paint state for one pane.
		 */
		struct NativeOutputPanePaintState
		{
				QRect            paneRect;
				int              scrollY{0};
				int              scrollMax{0};
				quint64          renderRevision{0};
				QVector<int>     visibleLineIndexes;
				QVector<quint64> visibleLineKeys;
				QVector<quint64> visibleLinePaintHashes;
				QVector<qint64>  visibleFirstRuntimeLineNumbers;
				QVector<qint64>  visibleLastRuntimeLineNumbers;
				QVector<int>     visibleLineTops;
				QVector<int>     visibleLineBottoms;
				bool             valid{false};
		};
		/**
		 * @brief Logical scrollbar state maintained independently of hidden presentation widgets.
		 */
		struct NativeOutputScrollState
		{
				int  minimum{0};
				int  maximum{0};
				int  pageStep{1};
				int  singleStep{1};
				int  value{0};
				bool valid{false};
		};
		/**
		 * @brief Native runtime append caller classification for temporary diagnostics.
		 */
		enum class NativeAppendDiagnosticKind
		{
			TailAppend,
			NonContiguousTailAppend,
			HeadTrimTailAppend,
			TailRestitch,
			RangeRestitch,
			SoftCacheInvalid,
			SoftRuntimeDisjoint,
			SoftNonContiguousNoOverlap,
			SoftRestitchFailure,
			SoftAppendStartOutOfRange,
			FullRebuild,
		};
		/**
		 * @brief Aggregated native append diagnostic counters.
		 */
		struct NativeAppendDiagnosticBucket
		{
				int count{0};
				int minStart{-1};
				int rebuiltTotal{0};
				int rebuiltMax{0};
		};
		/**
		 * @brief Native restitch failure classification for temporary diagnostics.
		 */
		enum class NativeRestitchFailureDiagnosticKind
		{
			RangeHeadTrim,
			RangeEmpty,
			RangeDropMiss,
			RangeAppendNoChange,
			LineHiddenOrOpen,
			LineRenderMiss,
			LineComposite,
			TailIndexMiss,
			TailAppendNoChange,
			HeadTrim,
		};
		[[nodiscard]] static quint64 nativeLineContentHash(const NativeOutputRenderLine &line);
		/**
		 * @brief Extends one cached logical line with another runtime source entry.
		 * @param line Cached logical render line to extend.
		 * @param lineNumber Stable runtime line number being appended.
		 * @param runtimeLineIndex Current runtime-buffer index of the appended entry.
		 * @param renderStart Rendered offset where the appended entry begins.
		 * @param prefixLength Rendered prefix length belonging to the appended entry.
		 * @param textLength Rendered source-text length belonging to the appended entry.
		 */
		static void extendNativeRuntimeLineRange(NativeOutputRenderLine &line, qint64 lineNumber,
		                                         qint64 runtimeLineIndex, int renderStart, int prefixLength,
		                                         int textLength);
		[[nodiscard]] static bool nativeRuntimeLineRangeContains(const NativeOutputRenderLine &line,
		                                                         qint64                        lineNumber);
		[[nodiscard]] static QPair<qint64, qint64> nativeRuntimeLineRange(const NativeOutputRenderLine &line);
		[[nodiscard]] static QVector<qint64> nativeRuntimeLineNumbers(const NativeOutputRenderLine &line);
		[[nodiscard]] int nativeRenderIndexForRuntimeLineNumber(qint64 lineNumber, bool searchFromTail) const;
		[[nodiscard]] static quint64 nativeRuntimeLineKey(const QVector<qint64> &lineNumbers,
		                                                  qint64                 firstRuntimeLineNumber,
		                                                  qint64                 lastRuntimeLineNumber);
		[[nodiscard]] static quint64 nativeRuntimeLineKey(const NativeOutputRenderLine &line);
		[[nodiscard]] quint64        nativeLayoutStyleKey() const;
		[[nodiscard]] QVector<WorldRuntime::StyleSpan> nativePartialOutputSpansForText() const;
		[[nodiscard]] bool                             nativeRenderBaseCacheMatchesCurrentSource() const;
		[[nodiscard]] bool
		     nativePartialRenderLineOverlayCurrent(const QVector<WorldRuntime::StyleSpan> &partialSpans,
			                                       bool appendToLastBaseLine) const;
		void removeNativePartialRenderLineOverlay() const;
		void applyNativePartialRenderLineOverlay() const;
		[[nodiscard]] const NativeOutputRenderLines &finalizeNativeOutputRenderLines() const;
		[[nodiscard]] QVector<QTextLayout::FormatRange>
		buildNativeFormatRanges(const NativeOutputRenderLine &line, const QFont &layoutFont) const;
		/**
		 * @brief Returns whether native layout cache is valid for current render inputs.
		 * @param lines Current native render lines.
		 * @param wrapWidthPixels Effective wrap width for runtime output.
		 * @param localWrapWidthPixels Effective wrap width for local echo/note output.
		 * @param lineSpacingSetting Current line-spacing percentage delta.
		 * @param layoutFont Current output font.
		 * @return `true` when layout caches can be used without rebuild.
		 */
		[[nodiscard]] bool nativeLayoutCacheReadyFor(const NativeOutputRenderLines &lines,
		                                             int wrapWidthPixels, int localWrapWidthPixels,
		                                             int lineSpacingSetting, const QFont &layoutFont) const;
		/**
		 * @brief Returns whether native layout slot/index structures match current render inputs.
		 * @param lines Current native render lines.
		 * @param wrapWidthPixels Effective wrap width for runtime output.
		 * @param localWrapWidthPixels Effective wrap width for local echo/note output.
		 * @param lineSpacingSetting Current line-spacing percentage delta.
		 * @param layoutFont Current output font.
		 * @return `true` when exact range materialization can use the current slot/index structures.
		 */
		[[nodiscard]] bool nativeLayoutRangeStateReadyFor(const NativeOutputRenderLines &lines,
		                                                  int wrapWidthPixels, int localWrapWidthPixels,
		                                                  int          lineSpacingSetting,
		                                                  const QFont &layoutFont) const;
		/**
		 * @brief Estimates visual rows for a native render line without shaping text.
		 * @param line Native render line.
		 * @param effectiveWrapWidth Effective wrap width for the line.
		 * @param fontMetrics Metrics for the active output font.
		 * @return Estimated visual row count.
		 */
		[[nodiscard]] static int estimateNativeLineRows(const NativeOutputRenderLine &line,
		                                                int                           effectiveWrapWidth,
		                                                const QFontMetrics           &fontMetrics);
		/** @brief Exact logical row advance derived from integer font metrics and spacing percent. */
		struct NativeRowAdvance
		{
				qint64              hundredths{0};
				/**
				 * @brief Converts an exact row offset to logical pixels.
				 * @param rows Visual-row offset.
				 * @return Canonical pixel coordinate.
				 */
				[[nodiscard]] qreal yForRows(qint64 rows) const;
				/**
				 * @brief Returns one row's logical height.
				 * @return Row advance in logical pixels.
				 */
				[[nodiscard]] qreal pixels() const
				{
					return yForRows(1);
				}
				/**
				 * @brief Resolves a pixel coordinate against canonical row boundaries.
				 * @param y Logical pixel coordinate.
				 * @param totalRows Total visual-row count.
				 * @return Clamped visual-row offset, or zero when empty.
				 */
				[[nodiscard]] qint64 rowAtY(qreal y, qint64 totalRows) const;
				/**
				 * @brief Compares exact geometry bases.
				 * @param other Geometry to compare.
				 * @return Whether both advances match.
				 */
				[[nodiscard]] bool   operator==(const NativeRowAdvance &other) const = default;
		};
		/**
		 * @brief Builds exact row geometry for the current renderer.
		 * @param font Output font.
		 * @param lineSpacingSetting Extra spacing percentage.
		 * @return Exact logical row advance.
		 */
		[[nodiscard]] static NativeRowAdvance nativeRowAdvance(const QFont &font, int lineSpacingSetting);
		/**
		 * @brief Commits the authoritative native-layout cache key and its derived content salt.
		 * @param wrapWidthPixels Effective wrap width for runtime output.
		 * @param localWrapWidthPixels Effective wrap width for local echo/note output.
		 * @param lineSpacingSetting Current line-spacing percentage delta.
		 * @param styleKey Current native-layout style key.
		 * @param defaultLineAdvance Exact visual-row geometry.
		 * @param layoutFont Current output font.
		 */
		void commitNativeLayoutCacheState(int wrapWidthPixels, int localWrapWidthPixels,
		                                  int lineSpacingSetting, quint64 styleKey,
		                                  NativeRowAdvance defaultLineAdvance, const QFont &layoutFont) const;
		/**
		 * @brief Refreshes approximate layout metadata for normalized line ranges.
		 * @param lines Current native render lines.
		 * @param ranges Sorted, merged half-open ranges to refresh.
		 * @param wrapWidthPixels Effective wrap width for runtime output.
		 * @param localWrapWidthPixels Effective wrap width for local echo/note output.
		 * @param layoutFont Current output font.
		 * @param layoutContentSalt Content salt committed with the native-layout cache key.
		 */
		void refreshNativeLayoutMetadataRanges(const NativeOutputRenderLines  &lines,
		                                       const QVector<QPair<int, int>> &ranges, int wrapWidthPixels,
		                                       int localWrapWidthPixels, const QFont &layoutFont,
		                                       quint64 layoutContentSalt) const;
		/**
		 * @brief Ensures exact native layouts for a bounded line range.
		 * @param lines Current native render lines.
		 * @param firstLine First line to materialize.
		 * @param lastLine Last line to materialize.
		 * @param wrapWidthPixels Effective wrap width for runtime output.
		 * @param localWrapWidthPixels Effective wrap width for local echo/note output.
		 * @param lineSpacingSetting Current line-spacing percentage delta.
		 * @param layoutFont Current output font.
		 * @return `true` when exact measurement changed cached cumulative heights.
		 */
		bool ensureNativeLayoutRange(const NativeOutputRenderLines &lines, int firstLine, int lastLine,
		                             int wrapWidthPixels, int localWrapWidthPixels, int lineSpacingSetting,
		                             const QFont &layoutFont) const;
		/**
		 * @brief Prepares native layout slot metadata without exact line shaping.
		 * @param lines Current native render lines.
		 * @param wrapWidthPixels Effective wrap width for runtime output.
		 * @param localWrapWidthPixels Effective wrap width for local echo/note output.
		 * @param lineSpacingSetting Current line-spacing percentage delta.
		 * @param layoutFont Current output font.
		 * @return `true` when range layout may proceed with slot and height metadata.
		 */
		bool prepareNativeLayoutRangeState(const NativeOutputRenderLines &lines, int wrapWidthPixels,
		                                   int localWrapWidthPixels, int lineSpacingSetting,
		                                   const QFont &layoutFont) const;
		/**
		 * @brief Computes split-pane head-trim adjustment from pre-trim layout state.
		 * @param delta Render cache delta that trimmed head lines.
		 * @param defaultLineAdvance Fallback exact row geometry.
		 * @param targetRevision Render revision that will consume the adjustment.
		 * @return Deferred adjustment; invalid when current layout state cannot produce one.
		 */
		[[nodiscard]] NativeSplitTopHeadTrimAdjustment
		                  nativeSplitTopHeadTrimAdjustmentForDelta(const NativeRenderCacheDelta &delta,
						                                           NativeRowAdvance              defaultLineAdvance,
						                                           quint64                       targetRevision = 0) const;
		/**
		 * @brief Clears pending split-pane head-trim compensation.
		 */
		void              clearNativeSplitTopHeadTrimAdjustment() const;
		/**
		 * @brief Clears pending split-pane head-trim compensation for the current render revision.
		 */
		void              clearCurrentNativeSplitTopHeadTrimAdjustment() const;
		/**
		 * @brief Clears the pending reviewed-viewport source anchor.
		 */
		void              clearNativePrimaryViewportAnchor() const;
		/**
		 * @brief Resolves the pending reviewed-viewport anchor at its delta-transformed position.
		 * @param lines Current native render lines.
		 * @return Resolved render-line index, or `-1` when the anchor cannot be used.
		 */
		[[nodiscard]] int resolveNativePrimaryViewportAnchorIndex(const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Makes layout heights affecting pending viewport restoration exact.
		 * @param lines Current native render lines.
		 * @param wrapWidthPixels Effective server-output wrap width.
		 * @param localWrapWidthPixels Effective local-output wrap width.
		 * @param lineSpacingSetting Configured output line spacing.
		 * @param layoutFont Font used by native output layout.
		 */
		void prepareNativePrimaryViewportAnchorLayout(const NativeOutputRenderLines &lines,
		                                              int wrapWidthPixels, int localWrapWidthPixels,
		                                              int lineSpacingSetting, const QFont &layoutFont) const;
		/**
		 * @brief Applies a successfully captured split-pane head-trim adjustment.
		 * @param adjustment Deferred adjustment to commit.
		 */
		void applyNativeSplitTopHeadTrimAdjustment(const NativeSplitTopHeadTrimAdjustment &adjustment) const;
		/** @brief Measures one native text layout using canonical row positions.
		 * @param lines Current render lines.
		 * @param index Logical line to measure.
		 * @param wrapWidthPixels Runtime-output wrap width.
		 * @param localWrapWidthPixels Local-output wrap width.
		 * @param defaultLineAdvance Exact visual-row geometry.
		 * @param layoutFont Output font.
		 * @param layoutContentSalt Current content cache salt.
		 * @return Measured visual-row count.
		 */
		int  ensureNativeLineLayout(const NativeOutputRenderLines &lines, int index, int wrapWidthPixels,
		                            int localWrapWidthPixels, NativeRowAdvance defaultLineAdvance,
		                            const QFont &layoutFont, quint64 layoutContentSalt) const;
		void ensureNativeLayoutCaches(const NativeOutputRenderLines &lines, int wrapWidthPixels,
		                              int localWrapWidthPixels, int lineSpacingSetting,
		                              const QFont &layoutFont) const;
		void refreshNativeLayoutExactPrefixFrom(int firstLine) const;
		/**
		 * @brief Per-render-line native layout cache state.
		 *
		 * Slots are kept in one indexed buffer so structural render-line deltas cannot
		 * desynchronize row estimates, exact layouts, hashes, and runtime identity.
		 */
		struct NativeLayoutSlot
		{
				quint64 runtimeLineKey{0};
				quint64 lineContentHash{0};
				int     visualRows{-1};
				uchar   rowsExact{0};
		};
		/**
		 * @brief Stable identity for one exact native text layout.
		 */
		struct NativeExactLayoutCacheKey
		{
				quint64            runtimeLineKey{0};
				quint64            lineContentHash{0};

				/**
				 * @brief Compares the runtime line and complete layout-content identity.
				 * @param other Cache key to compare.
				 * @return `true` when both keys identify the same exact layout.
				 */
				[[nodiscard]] bool operator==(const NativeExactLayoutCacheKey &other) const = default;

				/**
				 * @brief Hashes an exact native layout cache key.
				 * @param key Cache key to hash.
				 * @param seed Initial hash seed.
				 * @return Combined key hash.
				 */
				friend size_t      qHash(const NativeExactLayoutCacheKey &key, size_t seed = 0) noexcept
				{
					seed = ::qHash(key.runtimeLineKey, seed);
					return ::qHash(key.lineContentHash, seed);
				}
		};
		static constexpr int kNativeExactLayoutCacheLimit = 1024;
		/**
		 * @brief One normalized structural replacement applied to both native layout topology containers.
		 */
		struct NativeLayoutTopologyReplacement
		{
				int first{0};
				int removeCount{0};
				int insertCount{0};
				int expectedSize{0};
				int defaultVisualRows{1};
		};
		/**
		 * @brief Slot topology and exact geometry retained by stable runtime-line identity during reconciliation.
		 */
		struct NativeExactLayoutSlotSnapshot
		{
				NativeLayoutSlot slot;
				int              originalIndex{-1};
		};
		/**
		 * @brief Complete identity of one cached right-side miniwindow reservation result.
		 */
		struct WrapMarginReservationCacheKey
		{
				QRect              effectiveRect;
				QSize              clientSize;
				QSize              ownerSize;
				quint64            layoutRevision{0};
				bool               ownsRuntimeLayout{false};
				bool               textRectangleActive{false};

				/**
				 * @brief Compares every input that can affect the cached reservation.
				 * @param other Cache key to compare.
				 * @return `true` when both keys describe the same reservation inputs.
				 */
				[[nodiscard]] bool operator==(const WrapMarginReservationCacheKey &other) const = default;
		};
		/**
		 * @brief Captures slot topology and exact geometry that may survive a structural render-cache delta.
		 * @return Slots keyed by stable runtime-line identity.
		 */
		[[nodiscard]] QHash<quint64, NativeExactLayoutSlotSnapshot> captureNativeExactLayoutSlots() const;
		/**
		 * @brief Returns whether exact slots can safely be reconciled after an unexpected topology mismatch.
		 * @param lines Current native render lines.
		 * @param snapshots Slot topology captured before rebuilding mismatched metadata.
		 * @return `true` when retained lines form one contiguous stable sequence before new lines.
		 */
		[[nodiscard]] static bool nativeExactLayoutSnapshotReconciliationIsSafe(
		    const NativeOutputRenderLines                       &lines,
		    const QHash<quint64, NativeExactLayoutSlotSnapshot> &snapshots);
		/**
		 * @brief Restores exact geometry whose stable identity and visual content still match.
		 * @param lines Current native render lines.
		 * @param wrapWidthPixels Effective wrap width for runtime output.
		 * @param localWrapWidthPixels Effective wrap width for local echo/note output.
		 * @param layoutContentSalt Content salt committed with the native-layout cache key.
		 * @param snapshots Slot topology and exact layouts captured before the structural delta.
		 */
		void
		restoreNativeExactLayoutSlots(const NativeOutputRenderLines &lines, int wrapWidthPixels,
		                              int localWrapWidthPixels, quint64 layoutContentSalt,
		                              const QHash<quint64, NativeExactLayoutSlotSnapshot> &snapshots) const;
		/**
		 * @brief Indexes exact visual-row counts in stable circular segment-tree slots.
		 *
		 * Interior blocks contain 128..256 lines; edge blocks may be shorter. Unused
		 * leaves are zero. Head eviction and wraparound never relocate surviving blocks.
		 */
		struct NativeLayoutHeightIndex
		{
				/**
				 * @brief Returns the stored line count.
				 * @return Number of line heights.
				 */
				[[nodiscard]] qsizetype        size() const;
				/**
				 * @brief Tests whether no heights are stored.
				 * @return Whether the index is empty.
				 */
				[[nodiscard]] bool             isEmpty() const;
				/**
				 * @brief Reads a height.
				 * @param index Logical line index.
				 * @return Height, or zero outside the index.
				 */
				[[nodiscard]] qreal            heightAt(int index) const;
				/**
				 * @brief Reads a visual-row count.
				 * @param index Logical line index.
				 * @return Visual rows, or zero outside the index.
				 */
				[[nodiscard]] int              rowCountAt(int index) const;
				/**
				 * @brief Sums rows before a logical line.
				 * @param index Exclusive logical line end.
				 * @return Exact visual-row prefix.
				 */
				[[nodiscard]] qint64           rowPrefixAt(int index) const;
				/**
				 * @brief Resolves a coordinate to a visual row.
				 * @param y Logical pixel coordinate.
				 * @return Clamped visual-row offset, or zero when empty.
				 */
				[[nodiscard]] qint64           rowAtY(qreal y) const;
				/**
				 * @brief Reads the geometry basis.
				 * @return Exact row advance.
				 */
				[[nodiscard]] NativeRowAdvance rowAdvance() const
				{
					return m_rowAdvance;
				}
				/**
				 * @brief Sums preceding heights.
				 * @param index Exclusive logical end.
				 * @return Bounded prefix height.
				 */
				[[nodiscard]] qreal prefixHeightAt(int index) const;
				/**
				 * @brief Returns the document height.
				 * @return Sum of all stored heights.
				 */
				[[nodiscard]] qreal totalHeight() const;
				/**
				 * @brief Finds a line by height.
				 * @param y Document coordinate.
				 * @return Clamped line index, or zero when empty.
				 */
				[[nodiscard]] int   lineAtY(qreal y) const;
				/** @brief Releases storage and resets all logical state. */
				void                clear();
				/**
				 * @brief Reserves height and block storage.
				 * @param count Anticipated line count.
				 */
				void                reserve(qsizetype count);
				/**
				 * @brief Appends one visual-row count incrementally.
				 * @param rows Visual-row count clamped to nonnegative.
				 */
				void                append(int rows);
				/**
				 * @brief Resizes the logical tail.
				 * @param count Required line count.
				 * @param defaultRows Visual-row count of added lines.
				 */
				void                resize(qsizetype count, int defaultRows = 1);
				/**
				 * @brief Initializes uniform visual-row counts and their geometry basis.
				 * @param count Required line count.
				 * @param advance Exact row geometry.
				 * @param defaultRows Initial visual-row count.
				 */
				void                assign(qsizetype count, NativeRowAdvance advance, int defaultRows = 1);
				/**
				 * @brief Evicts oldest heights incrementally.
				 * @param count Maximum number of lines to remove.
				 */
				void                removeFront(qsizetype count);
				/**
				 * @brief Replaces a logical range while retaining unaffected blocks.
				 * @param replacement Validated replacement dimensions and default visual-row count.
				 */
				void                replace(const NativeLayoutTopologyReplacement &replacement);
				/**
				 * @brief Updates one stored visual-row count.
				 * @param index Logical line index.
				 * @param rows Nonnegative visual-row count.
				 */
				void                setRowCount(int index, int rows);
				/**
				 * @brief Refreshes block row counts from changed layout slots.
				 * @param firstLine First logical line to refresh.
				 * @param lastLineExclusive Exclusive logical end.
				 * @param layoutSlots Current visual-row metadata.
				 */
				void setLayoutSlotRowRange(int firstLine, int lastLineExclusive,
				                           const PagedIndexedRingBuffer<NativeLayoutSlot> &layoutSlots);
				/**
				 * @brief Exchanges complete index ownership.
				 * @param other Index to exchange with.
				 */
				void swap(NativeLayoutHeightIndex &other) noexcept;

			private:
				friend class ::tst_WorldView_Basic;

				static constexpr int kBlockSize        = 256;
				static constexpr int kMinimumBlockSize = kBlockSize / 2;
				/** @brief Stores line-count and height aggregates for a block or subtree. */
				struct BlockAggregate
				{
						int    lines{0};
						qint64 rows{0};
				};
				/** @brief Selects the aggregate used when locating a block. */
				enum class BlockMetric
				{
					Lines,
					Rows
				};
				/**
				 * @brief Maps a logical block to its slot.
				 * @param block Logical block index.
				 * @return Physical leaf slot.
				 */
				[[nodiscard]] int            blockSlot(int block) const;
				/**
				 * @brief Reads a logical block.
				 * @param block Logical block index.
				 * @return Block aggregate by value.
				 */
				[[nodiscard]] BlockAggregate blockAt(int block) const;
				/**
				 * @brief Grows storage only when necessary.
				 * @param count Required leaf capacity including spare slots.
				 */
				void                         ensureBlockCapacity(int count);
				/**
				 * @brief Recomputes one ancestor from its children.
				 * @param node Internal tree-node index.
				 */
				void                         updateBlockParent(int node);
				/**
				 * @brief Sets a leaf and its ancestors.
				 * @param slot Physical leaf slot.
				 * @param value Complete replacement aggregate.
				 */
				void                         setBlockSlot(int slot, BlockAggregate value);
				/**
				 * @brief Splices logical blocks by moving the smaller retained side.
				 * @param first First logical block to replace.
				 * @param removeCount Number of old blocks to remove.
				 * @param inserted Replacement block aggregates, independent of tree storage.
				 */
				void replaceBlocks(int first, int removeCount, std::span<const BlockAggregate> inserted);
				/**
				 * @brief Sums a physical leaf range.
				 * @param first First slot.
				 * @param last Exclusive end.
				 * @return Combined aggregate.
				 */
				[[nodiscard]] BlockAggregate physicalBlockRange(int first, int last) const;
				/**
				 * @brief Sums a logical block prefix across wraparound.
				 * @param count Exclusive block end.
				 * @return Combined aggregate.
				 */
				[[nodiscard]] BlockAggregate blockPrefix(int count) const;
				/**
				 * @brief Finds the first leaf exceeding an offset in a physical range.
				 * @param first First physical slot in the search.
				 * @param last Exclusive physical end.
				 * @param remaining Offset reduced by skipped aggregates.
				 * @param metric Aggregate used for selection.
				 * @param node Current tree node.
				 * @param low First slot covered by the node.
				 * @param high Exclusive end covered by the node.
				 * @return Physical slot, or `-1` if the range was skipped.
				 */
				[[nodiscard]] int findBlockInRange(int first, int last, qint64 &remaining, BlockMetric metric,
				                                   int node, int low, int high) const;
				/**
				 * @brief Selects in logical order.
				 * @param offset Nonnegative offset.
				 * @param metric Selection aggregate.
				 * @return Clamped logical block index.
				 */
				[[nodiscard]] int findBlock(qint64 offset, BlockMetric metric) const;
				/**
				 * @brief Sums stored visual-row counts in a bounded block.
				 * @param first First line.
				 * @param count Number of lines.
				 * @return Exact visual-row total.
				 */
				[[nodiscard]] qint64        sumRows(int first, int count) const;
				/**
				 * @brief Reads a line-count prefix.
				 * @param blockCount Exclusive block end.
				 * @return Number of preceding lines.
				 */
				[[nodiscard]] int           blockLengthPrefix(int blockCount) const;
				/**
				 * @brief Reads an exact visual-row prefix.
				 * @param blockCount Exclusive block end.
				 * @return Visual rows of preceding blocks.
				 */
				[[nodiscard]] qint64        blockRowPrefix(int blockCount) const;
				/**
				 * @brief Locates a line's block.
				 * @param lineIndex Logical line.
				 * @param prefixLines Optional preceding-line result.
				 * @return Logical block index.
				 */
				[[nodiscard]] int           blockForLine(int lineIndex, int *prefixLines) const;
				/**
				 * @brief Locates a visual row's block.
				 * @param row Visual-row offset.
				 * @param prefixRows Optional preceding-row result.
				 * @return Logical block index.
				 */
				[[nodiscard]] int           blockForRow(qint64 row, qint64 *prefixRows) const;

				PagedIndexedRingBuffer<int> m_visualRows;
				NativeRowAdvance            m_rowAdvance{100};
				QVector<BlockAggregate>     m_blockTree;
				int                         m_blockCapacity{0};
				int                         m_firstBlockSlot{0};
				int                         m_blockCount{0};
#ifndef NDEBUG
				quint64         m_blockTreeBuilds{0};
				quint64         m_blockTreeWrites{0};
				mutable quint64 m_blockQueryNodes{0};
#endif
		};
		[[nodiscard]] qreal              nativeLayoutCumulativeHeightAt(int index) const;
		[[nodiscard]] int                nativeLayoutLineAtY(qreal y) const;
		[[nodiscard]] const QTextLayout *nativeLayoutForLine(int index) const;
		/**
		 * @brief Builds native-render lines from runtime/standalone line state.
		 * @param reconcileDuringRuntimeBatch `true` to reconcile already-published runtime mutations while
		 * callback-visible state is captured inside an active presentation batch.
		 * @return Logical lines with merged soft-returns and style spans.
		 */
		[[nodiscard]] const NativeOutputRenderLines      &
		nativeOutputRenderLines(bool reconcileDuringRuntimeBatch = false) const;
		/**
		 * @brief Rebuilds native render-line cache from provided runtime entries.
		 * @param lines Source line entries.
		 * @param fromRuntimeSource `true` when cache should track live runtime line deltas.
		 */
		void rebuildNativeRenderCacheFromLineEntries(const IndexedRingBuffer<WorldRuntime::LineEntry> &lines,
		                                             bool fromRuntimeSource) const;
		/**
		 * @brief Marks the runtime-backed native render tail for local restitching.
		 */
		void markNativeRuntimeTailRestitchPending() const;
		/**
		 * @brief Marks a runtime-backed native render line for local restitching.
		 * @param runtimeLineIndex Zero-based runtime line index to restitch.
		 */
		void markNativeRuntimeLineRestitchPending(int runtimeLineIndex) const;
		/**
		 * @brief Marks runtime-backed native render cache for restitching from a runtime line.
		 * @param runtimeLineIndex Zero-based runtime line index where restitching starts.
		 * @param runtimeLineEndExclusive First runtime index known to be unchanged, or `-1` when unknown.
		 * @param structuralEdits Ordered physical-buffer edits since the preceding presentation state.
		 * @param removedHeadCount Number of entries evicted from the previously presented runtime head.
		 */
		void
		markNativeRuntimeRangeRestitchPending(int runtimeLineIndex, int runtimeLineEndExclusive,
		                                      std::span<const WorldRuntime::OutputBufferEdit> structuralEdits,
		                                      int removedHeadCount) const;
		/**
		 * @brief Maps pending runtime restitch coordinates through physical-buffer edits.
		 * @param structuralEdits Ordered physical-buffer edits to apply.
		 */
		void transformPendingNativeRuntimeRestitches(
		    std::span<const WorldRuntime::OutputBufferEdit> structuralEdits) const;
		/**
		 * @brief Clears pending exact structural-edit presentation state.
		 */
		void                           clearPendingNativeRuntimeStructuralEdits() const;
		/**
		 * @brief Restitches runtime output and synchronizes native layout/scroll state immediately.
		 * @param allowLayoutBuild `true` when range changes require current layout geometry now.
		 * @param followTail `true` to keep the live output pane at the tail.
		 */
		const NativeOutputRenderLines &synchronizeNativeRuntimeOutputPresentation(bool allowLayoutBuild,
		                                                                          bool followTail);
		/**
		 * @brief Requests coalesced runtime output presentation synchronization.
		 * @param allowLayoutBuild `true` when range changes require current layout geometry now.
		 * @param followTail `true` to keep the live output pane at the tail.
		 */
		void               requestNativeRuntimeOutputPresentationSync(bool allowLayoutBuild, bool followTail);
		/**
		 * @brief Invalidates callback-visible selection coordinates before deferred output presentation catches up.
		 */
		void               invalidateCallbackOutputSelectionPresentation();
		/**
		 * @brief Returns whether callback-visible output selection coordinates are active.
		 * @return `true` when native, resolved, or drag selection state exists.
		 */
		[[nodiscard]] bool hasActiveCallbackOutputSelection() const;
		/**
		 * @brief Samples selection coordinates without publishing pending runtime output.
		 * @return Start line/column and end line/column in the current callback view.
		 */
		[[nodiscard]] std::array<int, 4> callbackOutputSelectionBounds();
		/**
		 * @brief Resolves an internal query against a synchronous sparse projection.
		 * @param query Internal reader of the projected render rows.
		 */
		void withCallbackOutputProjection(const std::function<void(const NativeOutputRenderLines &)> &query);
		/** @brief Materializes completed logical rows before another batch can modify runtime storage. */
		void materializeCompletedOutputPresentation();

		/**
		 * @brief Returns whether the runtime tail advanced beyond the cached presentation tail.
		 * @return `true` when the current runtime tail has not yet been presented.
		 */
		[[nodiscard]] bool runtimeOutputTailAdvanced() const;
		/**
		 * @brief Stages a runtime mutation, detaching its partial overlay when no output batch is active.
		 * @param tailAdvanced Whether the runtime acquired a new presented tail line.
		 */
		void               prepareRuntimeOutputMutationPresentation(bool tailAdvanced) const;
		/**
		 * @brief Returns whether queued output work must complete before draw callbacks run.
		 * @return `true` while presentation or batched partial-clear work is pending.
		 */
		[[nodiscard]] bool hasPendingOutputPresentationWork() const;
		/**
		 * @brief Releases pending draw callbacks before requesting the repaint for completed presentation work.
		 * @param outputRevision Eligible output generation captured for this presentation pass.
		 * @param miniWindowsReady Whether this pass releases recorded graphics requests.
		 */
		void finalizeNativeOutputPresentationUpdate(quint64 outputRevision, bool miniWindowsReady);
		enum class SemanticOutputRepaint
		{
			None,
			Tail,
			PresentationDelta,
			PresentationVisible,
			Full
		};
		void               requestSemanticOutputRepaint(SemanticOutputRepaint repaint,
		                                                bool                  preserveDuringCallbackSuppression = false);
		void               queueSemanticOutputRepaint(SemanticOutputRepaint repaint);
		void               releaseSemanticOutputRepaint();
		/**
		 * @brief Checks whether automatic output must wait for its incoming chunk.
		 * @return Whether no newly ready chunk permits physical presentation.
		 */
		[[nodiscard]] bool shouldDeferIncomingPresentation() const;
		/**
		 * @brief Releases presentation demand recorded by a settled incoming prefix.
		 * @param outputRequested Whether the prefix requested output presentation.
		 * @param miniWindowsRequested Whether the prefix requested graphics presentation.
		 * @param drawRequested Whether the prefix accepted a draw notification.
		 */
		void presentReadyIncomingChunk(bool outputRequested, bool miniWindowsRequested, bool drawRequested);
		/**
		 * @brief Schedules already-recorded presentation requirements without creating draw demand.
		 * @param releaseOutputRequests Whether output requirements may be promoted to ready work.
		 */
		void scheduleNativeRuntimeOutputPresentationSync(bool releaseOutputRequests);

		/**
		 * @brief Tests row visibility while retaining pending rows for callback projections.
		 * @param entry Runtime or standalone row.
		 * @param runtimeIndex Index used to reconcile an excluded provisional row later.
		 * @return Whether the row belongs to the current render checkpoint.
		 */
		[[nodiscard]] bool    nativeOutputEntryVisible(const WorldRuntime::LineEntry &entry,
		                                               int                            runtimeIndex) const;

		SemanticOutputRepaint m_batchedSemanticOutputRepaint{SemanticOutputRepaint::None};
		/**
		 * @brief Invalidates queued output-presentation work from the previous runtime binding.
		 */
		void                  resetNativeOutputPresentationRequestState();
		/**
		 * @brief Records one native append/rebuild diagnostic sample.
		 * @param kind Append caller classification.
		 * @param runtimeStartIndex Runtime line index where rebuilding started.
		 * @param rebuiltRuntimeCount Runtime line count rebuilt by the caller.
		 */
		void recordNativeAppendDiagnostic(NativeAppendDiagnosticKind kind, int runtimeStartIndex,
		                                  int rebuiltRuntimeCount) const;
		void recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind kind,
		                                           int runtimeStartIndex) const;
		/**
		 * @brief Logs and clears pending native append diagnostics.
		 */
		void logAndResetNativeAppendDiagnostics() const;
		/**
		 * @brief Advances native render cache revision and records a coarse delta.
		 * @param kind Delta classification.
		 * @param oldLineCount Native render-line count before mutation.
		 * @param tailLineMutated `true` when the previous tail logical line text changed.
		 * @param headTrimCount Number of trimmed head logical lines, when applicable.
		 * @param stablePrefixCount Number of stable render lines before a middle restitch.
		 * @param headLineMutated `true` when the post-trim head logical line text changed.
		 * @param tailRuntimeSourcesUnchanged Whether existing runtime fragments in the tail retain their offsets.
		 */
		void bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind kind, int oldLineCount,
		                                       bool tailLineMutated = false, int headTrimCount = 0,
		                                       int stablePrefixCount = 0, bool headLineMutated = false,
		                                       bool tailRuntimeSourcesUnchanged = false) const;
		/**
		 * @brief Advances native render cache revision for a runtime range restitch.
		 * @param oldLineCount Native render-line count before mutation.
		 * @param tailLineMutated `true` when the previous tail logical line text changed.
		 * @param headTrimCount Number of trimmed head logical lines before range replacement.
		 * @param stablePrefixCount Number of stable render lines before the restitched range.
		 * @param headLineMutated `true` when the post-trim head logical line text changed.
		 * @param replaceFirstLine Post-trim render-line index where replacement starts.
		 * @param removedLineCount Number of old render lines removed at @p replaceFirstLine.
		 * @param insertedLineCount Number of new render lines inserted at @p replaceFirstLine.
		 */
		void bumpNativeRuntimeRangeRestitchRenderLineCacheRevision(int oldLineCount, bool tailLineMutated,
		                                                           int headTrimCount, int stablePrefixCount,
		                                                           bool headLineMutated, int replaceFirstLine,
		                                                           int removedLineCount,
		                                                           int insertedLineCount) const;
		/**
		 * @brief Commits a prepared native render-cache delta to the revision log.
		 * @param delta Prepared delta with pre-revision fields filled in.
		 */
		void commitNativeRenderCacheDelta(NativeRenderCacheDelta delta) const;
		/**
		 * @brief Records one ordered logical text replacement for accessibility consumers.
		 * @param firstLine First line replaced in the pre-edit render state.
		 * @param removedLines Removed logical line texts.
		 * @param insertedLines Inserted logical line texts.
		 */
		void recordNativeRenderTextEdit(int firstLine, QVector<QString> removedLines,
		                                QVector<QString> insertedLines) const;
		/**
		 * @brief Copies one render-line text range for a transient accessibility edit.
		 * @param firstLine First line to copy.
		 * @param lineCount Number of lines to copy.
		 * @return Implicitly shared line-text snapshots.
		 */
		[[nodiscard]] QVector<QString> nativeRenderTextRange(int firstLine, int lineCount) const;
		/**
		 * @brief Applies one shared logical render revision to this view's local presentation state.
		 * @param delta Shared render revision to consume.
		 */
		void consumeNativeRenderCacheDelta(const NativeRenderCacheDelta &delta) const;
		/**
		 * @brief Transforms the persistent output-find cursor through a render-cache delta.
		 * @param delta Committed native render-cache delta.
		 */
		void transformOutputFindCursorForNativeRenderDelta(const NativeRenderCacheDelta &delta) const;
		/**
		 * @brief Invalidates the output-find cursor while preserving find options and history.
		 */
		void invalidateOutputFindCursor() const;
		/**
		 * @brief Returns whether native output interaction mode is active.
		 */
		[[nodiscard]] bool nativeOutputInteractionActive() const;
		/**
		 * @brief One native output hit-test position.
		 */
		struct NativeOutputPosition
		{
				int line{-1};
				int column{0};
		};
		/**
		 * @brief Stable identity for a native output position's render line.
		 */
		struct NativeOutputPositionIdentity
		{
				quint64 lineKey{0};
				qint64  firstRuntimeLineNumber{0};
				qint64  lastRuntimeLineNumber{0};
		};
		/**
		 * @brief Controls how a source boundary follows text inserted exactly at that boundary.
		 */
		enum class NativeOutputSourceAnchorGravity
		{
			Left,
			Right,
		};
		/**
		 * @brief Identifies the backing store for a rendered output fragment.
		 */
		enum class NativeOutputSourceFragmentKind
		{
			RuntimeLinePrefix,
			RuntimeLine,
			PartialOutput,
		};
		/**
		 * @brief Stable position inside one runtime output source fragment.
		 */
		struct NativeOutputSourceAnchor
		{
				NativeOutputSourceFragmentKind  kind{NativeOutputSourceFragmentKind::RuntimeLine};
				qint64                          lineNumber{0};
				quint64                         partialRevision{0};
				int                             fragmentOffset{0};
				NativeOutputSourceAnchorGravity gravity{NativeOutputSourceAnchorGravity::Left};
				QString                         fragmentSnapshot;
				bool                            valid{false};
		};
		/** @brief Location of a reviewed fragment reported by the renderer. */
		struct OutputKeyboardReviewSourceLocation
		{
				int row{-1};
				int start{0};
				int length{0};
		};
		/** @brief Keyboard caret position and its backing output source. */
		struct OutputKeyboardReview
		{
				NativeOutputPosition     position;
				NativeOutputSourceAnchor source;
				bool                     needsSourceResolution{false};
				bool                     pendingFind{false}; ///< Find seed awaiting a keyboard review action.
				OutputKeyboardReviewSourceLocation rebuiltSource{};
		};
		/**
		 * @brief Returns the keyboard anchor for the shared render model being rebuilt.
		 * @return The view owning the anchor, or null when none belongs to this committed model.
		 */
		[[nodiscard]] const WorldView *outputKeyboardReviewOwnerForRenderUpdate() const;
		/**
		 * @brief Captures the review source and any reserved runtime identity for a partial line.
		 * @param lines Current native render lines.
		 * @param position Keyboard review position to anchor.
		 * @return Source fragment and offset for the position.
		 */
		[[nodiscard]] NativeOutputSourceAnchor
		captureOutputKeyboardReviewSource(const NativeOutputRenderLines &lines,
		                                  const NativeOutputPosition    &position) const;
		/**
		 * @brief Converts a rebuilt runtime span into the caret's fragment location.
		 * @param row Render row containing the span.
		 * @param span Rendered coordinates of the matching runtime source.
		 * @return Location of the requested fragment, with zero length when its prefix disappeared.
		 */
		[[nodiscard]] OutputKeyboardReviewSourceLocation
		     outputKeyboardReviewSourceLocation(int                                              row,
			                                    const WorldOutputRenderModel::RuntimeSourceSpan &span) const;
		/**
		 * @brief Updates the review caret using the renderer's known fragment coordinates.
		 * @param lines Current render rows.
		 * @param location Exact coordinates of the current source fragment.
		 */
		void rebaseOutputKeyboardReviewSource(const NativeOutputRenderLines            &lines,
		                                      const OutputKeyboardReviewSourceLocation &location) const;
		/**
		 * @brief Rebases the keyboard review caret through one published render change.
		 * @param delta Shared render revision to consume.
		 */
		void transformOutputKeyboardReview(const NativeRenderCacheDelta &delta) const;
		/**
		 * @brief Resolves the keyboard review caret against the current output.
		 * @param lines Current native render lines.
		 * @return Current review position, or an invalid position when there is no keyboard caret.
		 */
		[[nodiscard]] NativeOutputPosition
		     outputKeyboardReviewPosition(const NativeOutputRenderLines &lines) const;
		/**
		 * @brief Moves the keyboard review caret and speaks the requested output.
		 * @param action Keyboard review action to perform.
		 */
		void moveOutputKeyboardReview(OutputReviewAction action) const;
		/**
		 * @brief One rendered source fragment used to translate source and render coordinates.
		 */
		struct NativeOutputSourceFragment
		{
				NativeOutputSourceFragmentKind kind{NativeOutputSourceFragmentKind::RuntimeLine};
				qint64                         lineNumber{0};
				quint64                        partialRevision{0};
				int                            renderStart{0};
				int                            renderLength{0};
		};
		/**
		 * @brief Native output selection state tracked independently of QTextCursor.
		 */
		struct NativeOutputSelectionState
		{
				bool                         hasSelection{false};
				bool                         dragging{false};
				WrapTextBrowser             *sourceView{nullptr};
				NativeOutputPosition         anchor;
				NativeOutputPosition         cursor;
				NativeOutputPosition         start;
				NativeOutputPosition         end;
				NativeOutputPositionIdentity anchorIdentity;
				NativeOutputPositionIdentity cursorIdentity;
				NativeOutputSourceAnchor     anchorSource;
				NativeOutputSourceAnchor     cursorSource;
				bool                         anchorSourceResolutionPending{false};
				bool                         cursorSourceResolutionPending{false};
				/** @brief Coordinates describe pending output until resolved against a published model. */
				bool                         usesPendingOutputCoordinates{false};
				quint64                      renderRevision{0};
		};
		/** @brief Selection owned only by the current synchronous output projection. */
		struct NativeOutputProjectionState
		{
				NativeOutputSelectionState selection;
				bool                       followsCompletedDeltas{false};
		};
		/**
		 * @brief Result of transforming one tracked endpoint through a render-cache delta.
		 */
		struct NativeOutputEndpointDeltaTransform
		{
				bool sourceResolutionRequired{false};
		};
		/**
		 * @brief Transforms one render position through a native render-cache delta.
		 * @param position Position to transform in place.
		 * @param delta Render-cache delta to apply.
		 * @param trackTailMutation Whether the tail mutation can change the endpoint's source.
		 * @return Transform result describing whether source-fragment resolution remains necessary.
		 */
		[[nodiscard]] static NativeOutputEndpointDeltaTransform
		     transformNativeOutputEndpointForDelta(NativeOutputPosition         &position,
			                                       const NativeRenderCacheDelta &delta,
			                                       bool                          trackTailMutation = true);
		/**
		 * @brief Transforms active native output selection endpoints through a render-cache delta.
		 * @param delta Render-cache delta to apply.
		 */
		void transformNativeOutputSelectionForNativeRenderDelta(const NativeRenderCacheDelta &delta) const;
		/**
		 * @brief Advances matching selection coordinates or requests source validation for a different basis.
		 * @param selection Selection whose coordinates and source-resolution flags are advanced.
		 * @param delta Render delta whose source revision identifies its coordinate basis.
		 */
		static void transformNativeOutputSelectionStateForDelta(NativeOutputSelectionState   &selection,
		                                                        const NativeRenderCacheDelta &delta);
		/**
		 * @brief Existing word selection captured across Qt's double-click mouse sequence.
		 */
		struct NativeOutputWordSelectionCandidate
		{
				bool                         valid{false};
				WrapTextBrowser             *sourceView{nullptr};
				NativeOutputPositionIdentity lineIdentity;
				int                          line{-1};
				int                          startColumn{0};
				int                          endColumn{0};
				quint64                      renderRevision{0};
		};
		/**
		 * @brief Result of resolving stored native output selection against current render lines.
		 */
		enum class NativeOutputSelectionResolveResult
		{
			Unmapped,
			MappedCollapsed,
			MappedSelection,
		};
		/**
		 * @brief Returns the output word at a previously resolved native-output hit position.
		 * @param position Native output hit position.
		 * @return Word at @p position, or an empty string when no word is present.
		 */
		[[nodiscard]] QString wordAtNativeOutputPosition(const NativeOutputPosition &position) const;
		/**
		 * @brief Resolves the non-delimiter word range containing a native output position.
		 * @param position Native output position to inspect.
		 * @param start Receives the inclusive word start.
		 * @param end Receives the exclusive word end.
		 * @return `true` when @p position lies on a word.
		 */
		[[nodiscard]] bool    nativeOutputWordRange(const NativeOutputPosition &position,
		                                            NativeOutputPosition       &start,
		                                            NativeOutputPosition       &end) const;
		/**
		 * @brief Schedules a completed link click after Qt's platform double-click interval.
		 * @param href Link action captured on release.
		 */
		void                  scheduleHyperlinkActivation(const QString &href);
		/**
		 * @brief Immediately dispatches the pending link activation, if any.
		 */
		void                  dispatchPendingHyperlinkActivation();
		/**
		 * @brief Cancels the pending link activation, if any.
		 */
		void                  cancelPendingHyperlinkActivation();
		/**
		 * @brief Starts or stops edge scrolling for a drag originating in the primary output pane.
		 * @param globalPos Pointer position in global coordinates.
		 */
		void                  updateNativeOutputSelectionAutoScroll(const QPoint &globalPos) const;
		/**
		 * @brief Scrolls exposed output once and extends the active drag selection to the pointer.
		 */
		void                  nativeOutputSelectionAutoScrollTick();
		/**
		 * @brief Hit-tests a point in an output viewport against native output lines.
		 * @param view Source output view.
		 * @param viewPos Viewport-local point.
		 * @param position Output line/column position.
		 * @param href Optional hyperlink href at hit point.
		 * @param hint Optional hyperlink hint at hit point.
		 * @param allowCacheBuild `true` to materialize the needed layout range on demand, `false` to
		 *        query only when cache is ready.
		 * @param requireTextHit `true` to require the point to fall inside rendered text glyph bounds.
		 * @param textHit Optional output set to `true` when the point is over rendered text glyph bounds.
		 * @return `true` when hit maps inside the rendered output surface.
		 */
		[[nodiscard]] bool    nativeOutputHitTest(const WrapTextBrowser *view, const QPoint &viewPos,
		                                          NativeOutputPosition &position, QString *href = nullptr,
		                                          QString *hint = nullptr, bool allowCacheBuild = true,
		                                          bool requireTextHit = false, bool *textHit = nullptr) const;
		/**
		 * @brief Resolves the global screen rectangle for a native-output character position.
		 * @param view Source output view.
		 * @param position Output line/column position.
		 * @param globalRect Output global character rectangle when resolution succeeds.
		 * @return `true` when @p position maps to a visible native output character/caret rectangle.
		 */
		[[nodiscard]] bool    nativeOutputCharacterRect(const WrapTextBrowser      *view,
		                                                const NativeOutputPosition &position,
		                                                QRect                      &globalRect) const;
		/**
		 * @brief Scrolls an output pane until the requested native output line range is visible.
		 * @param view Output pane to scroll.
		 * @param firstLine First zero-based native render line to reveal.
		 * @param lastLine Last zero-based native render line to reveal.
		 * @param notifyReviewTarget Emit review speech/accessibility updates when the primary output
		 * remains split.
		 */
		void scrollNativeOutputRangeIntoView(const WrapTextBrowser *view, int firstLine, int lastLine,
		                                     bool notifyReviewTarget = true) const;
		/**
		 * @brief Resolves native-output hit-test information for a mouse event source widget.
		 * @param watched Event source widget from the installed event filter.
		 * @param event Mouse event carrying viewport/widget-relative coordinates.
		 * @param view Resolved output view corresponding to @p watched.
		 * @param viewPos Resolved viewport-local mouse position.
		 * @param position Output line/column hit position.
		 * @param href Optional hyperlink href at hit point.
		 * @param hint Optional hyperlink hint at hit point.
		 * @param allowCacheBuild `true` to materialize the needed layout range on demand, `false` to
		 *        query only when cache is ready.
		 * @param textHit Optional output set to `true` when the event point is over rendered text glyph bounds.
		 * @return `true` when event position maps to native output text.
		 */
		[[nodiscard]] bool nativeOutputHitTestForMouseEvent(const QWidget *watched, const QMouseEvent *event,
		                                                    WrapTextBrowser *&view, QPoint &viewPos,
		                                                    NativeOutputPosition &position,
		                                                    QString *href = nullptr, QString *hint = nullptr,
		                                                    bool  allowCacheBuild = true,
		                                                    bool *textHit         = nullptr) const;
		/**
		 * @brief Hit-tests a global point against visible native output panes.
		 * @param globalPos Global screen coordinate.
		 * @param view Matched output view.
		 * @param position Output line/column position.
		 * @param href Optional hyperlink href at hit point.
		 * @param hint Optional hyperlink hint at hit point.
		 * @param allowCacheBuild `true` to materialize the needed layout range on demand.
		 * @param requireTextHit `true` to require the point to fall inside rendered text glyph bounds.
		 * @param textHit Optional output set to `true` when the point is over rendered text glyph bounds.
		 * @return `true` when point maps to native output.
		 */
		[[nodiscard]] bool nativeOutputHitTestGlobal(const QPoint &globalPos, WrapTextBrowser *&view,
		                                             NativeOutputPosition &position, QString *href = nullptr,
		                                             QString *hint = nullptr, bool allowCacheBuild = true,
		                                             bool  requireTextHit = false,
		                                             bool *textHit        = nullptr) const;
		/**
		 * @brief Hit-tests a global drag point in the selection's source pane, clamping to its viewport.
		 * @param globalPos Global screen coordinate.
		 * @param position Output line/column position.
		 * @param href Optional hyperlink href at hit point.
		 * @param hint Optional hyperlink hint at hit point.
		 * @param textHit Optional output set to `true` when the point is over rendered text glyph bounds.
		 * @return `true` when point maps to native output.
		 */
		[[nodiscard]] bool nativeOutputDragHitTestGlobal(const QPoint         &globalPos,
		                                                 NativeOutputPosition &position,
		                                                 QString *href = nullptr, QString *hint = nullptr,
		                                                 bool *textHit = nullptr) const;
		/**
		 * @brief Clears native output selection state.
		 * @param notify Emit selection changed flow when state changes.
		 * @param preserveFindReview Keep a pending Find review position when a render edit clears selection.
		 */
		void               clearNativeOutputSelection(bool notify = true, bool preserveFindReview = false);
		/**
		 * @brief Applies pending render-cache remapping to native selection line indices.
		 * @param lines Current native render lines.
		 */
		void               applyPendingNativeSelectionRenderDelta(const NativeOutputRenderLines &lines);
		/**
		 * @brief Resolves current native selection state without mutating stored selection.
		 * @param lines Current native render lines.
		 * @param selection Receives resolved selection state.
		 * @return Resolution status for current render lines.
		 */
		[[nodiscard]] NativeOutputSelectionResolveResult
		resolveNativeOutputSelectionStateForLines(const NativeOutputRenderLines &lines,
		                                          NativeOutputSelectionState    &selection) const;
		/**
		 * @brief Resolves an explicit selection against the active model without mutating its source.
		 * @param lines Logical rows in the active completed or projected model.
		 * @param source Selection captured in the corresponding coordinate basis.
		 * @param selection Receives resolved coordinates and owned source anchors.
		 * @return Resolution status for the supplied rows.
		 */
		[[nodiscard]] NativeOutputSelectionResolveResult
		resolveNativeOutputSelectionStateForLines(const NativeOutputRenderLines    &lines,
		                                          const NativeOutputSelectionState &source,
		                                          NativeOutputSelectionState       &selection) const;
		/**
		 * @brief Captures stable line identity for a native output position.
		 * @param lines Current native render lines.
		 * @param position Native output position.
		 * @return Stable identity for @p position.
		 */
		[[nodiscard]] static NativeOutputPositionIdentity
		                          nativeOutputIdentityForPosition(const NativeOutputRenderLines &lines,
								                                  const NativeOutputPosition    &position);
		/**
		 * @brief Remaps a native output position after render-cache mutation.
		 * @param position Position to remap in-place.
		 * @param identity Stable identity captured before cache mutation.
		 * @param lines Current native render lines.
		 * @param expectedLineIndex Best known current render-line index.
		 * @return `true` when the position could be remapped.
		 */
		[[nodiscard]] static bool remapNativeOutputPosition(NativeOutputPosition               &position,
		                                                    const NativeOutputPositionIdentity &identity,
		                                                    const NativeOutputRenderLines      &lines,
		                                                    int expectedLineIndex);
		/**
		 * @brief Reconstructs source fragments contributing to one native render line.
		 * @param lines Current native render lines.
		 * @param lineIndex Native render line index to inspect.
		 * @return Source fragments in rendered order.
		 */
		[[nodiscard]] QVector<NativeOutputSourceFragment>
		nativeOutputSourceFragments(const NativeOutputRenderLines &lines, int lineIndex) const;
		/**
		 * @brief Captures a stable source anchor for a rendered output position.
		 * @param lines Current native render lines.
		 * @param position Rendered position to capture.
		 * @param preferPreviousFragment Use the preceding fragment at a shared boundary when `true`.
		 * @param gravity Boundary behavior for an insertion at the captured offset.
		 * @return Captured source anchor, or an invalid anchor when no backing fragment exists.
		 */
		[[nodiscard]] NativeOutputSourceAnchor
		captureNativeOutputSourceAnchor(const NativeOutputRenderLines &lines,
		                                const NativeOutputPosition &position, bool preferPreviousFragment,
		                                NativeOutputSourceAnchorGravity gravity) const;
		/**
		 * @brief Resolves and advances a stable source anchor in current render lines.
		 * @param anchor Source anchor to resolve and update to current fragment text.
		 * @param lines Current native render lines.
		 * @param expectedLineIndex Best known current render-line index.
		 * @param candidateFirstLine First additional candidate render line.
		 * @param candidateLastLineExclusive One past the last additional candidate render line.
		 * @param position Receives the resolved render position.
		 * @param fragmentCache Optional per-operation cache of reconstructed source fragments.
		 * @return `true` when the exact source fragment still exists in the candidate range.
		 */
		[[nodiscard]] bool resolveNativeOutputSourceAnchor(
		    NativeOutputSourceAnchor &anchor, const NativeOutputRenderLines &lines, int expectedLineIndex,
		    int candidateFirstLine, int candidateLastLineExclusive, NativeOutputPosition &position,
		    QHash<int, QVector<NativeOutputSourceFragment>> *fragmentCache = nullptr) const;
		/**
		 * @brief Rebinds active anchors from one partial revision to a runtime line.
		 * @param partialLineRevision Stable partial-line identity being replaced.
		 * @param runtimeLineNumber Stable runtime line number replacing the partial output.
		 */
		void rebindNativePartialOutputAnchors(quint64 partialLineRevision, qint64 runtimeLineNumber) const;
		/**
		 * @brief Clears native selection when its source view no longer has a viewport.
		 * @param view Output view associated with the current selection.
		 */
		void clearNativeSelectionIfSourceViewportMissing(const WrapTextBrowser *view);
		/**
		 * @brief Updates native output selection state from anchor/cursor positions.
		 * @param sourceView Originating output view.
		 * @param anchor Selection anchor position.
		 * @param cursor Current cursor position.
		 * @param dragging Whether selection drag is currently active.
		 */
		void setNativeOutputSelection(const WrapTextBrowser *sourceView, const NativeOutputPosition &anchor,
		                              const NativeOutputPosition &cursor, bool dragging);
		/**
		 * @brief Publishes selection side effects after any borrowed query projection has ended.
		 * @param previousSelection Selection before the semantic change.
		 */
		void publishNativeOutputSelectionChange(const NativeOutputSelectionState &previousSelection);
		/**
		 * @brief Builds owned clipboard HTML without publishing selection or render changes.
		 * @return Complete clipboard HTML, or an empty string when no output is selected.
		 */
		[[nodiscard]] QString nativeOutputSelectionClipboardHtml() const;
		/**
		 * @brief Resolves native output selection bounds using legacy API coordinate semantics.
		 * @param startLine Receives the one-based selection start line.
		 * @param startColumn Receives the one-based selection start column.
		 * @param endLine Receives the one-based selection end line.
		 * @param endColumn Receives the one-based selection end column.
		 * @return `true` when a native output selection is active.
		 */
		[[nodiscard]] bool    nativeOutputSelectionBounds(int &startLine, int &startColumn, int &endLine,
		                                                  int &endColumn) const;
		/**
		 * @brief Returns selected native output text.
		 */
		[[nodiscard]] QString nativeOutputSelectionText() const;
		/**
		 * @brief Returns selected native output text as HTML.
		 */
		[[nodiscard]] QString nativeOutputSelectionHtml() const;
		/**
		 * @brief Handles native output mouse interactions for selection and hyperlinks.
		 * @return `true` when event is consumed.
		 */
		bool                  handleNativeOutputMouseEvent(const QEvent *event, const QWidget *watched);
		/**
		 * @brief Applies output-selection changed side effects and notifications.
		 * @param hasSelection Whether a non-empty output selection is active.
		 * @param startLine One-based inclusive selection start line.
		 * @param startColumn One-based inclusive selection start column.
		 * @param endLine One-based inclusive selection end line.
		 * @param endColumn One-based exclusive selection end column.
		 * @param allowClipboardCopy Allow auto-copy side effects for user-initiated selection changes.
		 */
		void applyResolvedOutputSelection(bool hasSelection, int startLine, int startColumn, int endLine,
		                                  int endColumn, bool allowClipboardCopy = true);
		/**
		 * @brief Marks that user initiated a manual scroll action.
		 */
		void noteUserScrollAction();
		/**
		 * @brief Applies a semantic output viewport scroll and notifies draw callbacks on change.
		 * @param bar Scroll bar controlling the viewport.
		 * @param target Requested scroll position.
		 * @param preserveDuringCallbackSuppression Preserve user/accessibility changes made while a draw
		 * callback is presenting its own output.
		 * @return `true` when the viewport position changed.
		 */
		bool setSemanticOutputScrollPosition(QScrollBar *bar, int target,
		                                     bool preserveDuringCallbackSuppression = true);
		/**
		 * @brief Notifies draw callbacks after a semantic viewport presentation change.
		 * @param preserveDuringCallbackSuppression Preserve the notification across callback presentation.
		 */
		void notifySemanticOutputViewportChanged(bool preserveDuringCallbackSuppression);
		/**
		 * @brief Synchronizes split and accessibility review state after top-pane output scrolling.
		 * @param notifyReviewTarget Emit review speech/accessibility updates when the view remains split.
		 * @param forceReviewTargetNotify Emit review speech/accessibility even when the caret is unchanged.
		 */
		void syncOutputScrollbackReviewState(bool notifyReviewTarget      = true,
		                                     bool forceReviewTargetNotify = false);
		/**
		 * @brief Scrolls synchronized output by visual lines and updates split and review state once.
		 * @param lineCount Signed line count, negative for upward scrolling.
		 */
		void scrollOutputLines(int lineCount);
		/**
		 * @brief Enables/disables scrollback split mode.
		 * @param active Activate split mode when `true`.
		 */
		void setScrollbackSplitActive(bool active);
		/**
		 * @brief Applies the stored live-pane ratio to the active output split.
		 */
		void applyScrollbackSplitRatio();
		/**
		 * @brief Captures a user-selected live-pane ratio from the current splitter geometry.
		 */
		void captureScrollbackSplitRatio();
		/**
		 * @brief Persists a user-selected live-pane ratio to the attached world.
		 */
		void persistScrollbackSplitRatio();
		/**
		 * @brief Scrolls target output view to end.
		 * @param view Target output view.
		 */
		void scrollViewToEnd(const WrapTextBrowser *view);
		/**
		 * @brief Maps global point to output stack coordinates.
		 * @param globalPos Global screen coordinate.
		 * @return Output-stack-local coordinate.
		 */
		[[nodiscard]] QPoint mapEventToOutputStack(const QPoint &globalPos) const;
		/**
		 * @brief Maps source-local point to output stack coordinates.
		 * @param localPos Source-local coordinate.
		 * @param source Source widget.
		 * @return Output-stack-local coordinate.
		 */
		QPoint               mapEventToOutputStack(const QPointF &localPos, const QWidget *source) const;
		/**
		 * @brief Hit-tests miniwindow and hotspot at output-local position.
		 * @param localPos Output-local coordinate.
		 * @param hotspotId Output hotspot id when matched.
		 * @param windowName Output miniwindow name when matched.
		 * @param includeUnderneath Include underneath miniwindows when `true`.
		 * @return Matched miniwindow, or `nullptr`.
		 */
		MiniWindow *hitTestMiniWindow(const QPoint &localPos, QString &hotspotId, QString &windowName,
		                              bool includeUnderneath = false) const;
		/**
		 * @brief Handles miniwindow mouse-move event.
		 * @param event Mouse event payload.
		 * @param source Source widget.
		 * @return `true` when event is consumed.
		 */
		bool        handleMiniWindowMouseMove(const QMouseEvent *event, const QWidget *source);
		/**
		 * @brief Handles a miniwindow mouse-move event or a stationary hover-state refresh.
		 * @param event Mouse event payload.
		 * @param source Source widget.
		 * @param invokeRepeatedMouseOverCallback Invoke a repeat-enabled mouse-over callback for an unchanged
		 * hotspot when `true`.
		 * @return `true` when event is consumed.
		 */
		bool        handleMiniWindowMouseMove(const QMouseEvent *event, const QWidget *source,
		                                      bool invokeRepeatedMouseOverCallback);
		/**
		 * @brief Handles mouse movement while requiring the resolved hotspot to be one exact added instance.
		 * @param event Mouse event payload.
		 * @param source Source widget.
		 * @param invokeRepeatedMouseOverCallback Invoke repeat-enabled mouse-over callbacks when `true`.
		 * @param requiredAddedHotspots Exact newly added instances eligible for this synthetic move.
		 * @return `true` when event is consumed.
		 */
		bool        handleMiniWindowMouseMove(const QMouseEvent *event, const QWidget *source,
		                                      bool                                invokeRepeatedMouseOverCallback,
		                                      const MiniWindowHotspotInstanceMap *requiredAddedHotspots);
		/**
		 * @brief Updates script-visible miniwindow mouse coordinates for a callback.
		 * @param window Miniwindow receiving the callback.
		 * @param displayLocal Output-stack-local display coordinate.
		 * @param updateWindowRelativePosition Update WindowInfo 14/15 when `true`.
		 * @param exposeCanonicalClientPosition Convert WindowInfo 17/18 through the active layer scale.
		 */
		void        setMiniWindowCallbackMousePosition(MiniWindow &window, const QPoint &displayLocal,
		                                               bool updateWindowRelativePosition,
		                                               bool exposeCanonicalClientPosition) const;
		/**
		 * @brief Queues a captured miniwindow drag callback for the latest mouse position.
		 * @param callbackLocal Output-stack-local mouse coordinate to expose to Lua.
		 */
		void        scheduleCapturedMiniWindowDragMove(const QPoint &callbackLocal);
		/**
		 * @brief Dispatches the pending captured miniwindow drag callback before release processing.
		 * @param callbackLocal Output-stack-local mouse coordinate to expose to Lua.
		 */
		void        flushPendingCapturedMiniWindowDragMove(const QPoint &callbackLocal);
		/**
		 * @brief Dispatches the latest queued captured miniwindow drag callback.
		 */
		void        dispatchPendingCapturedMiniWindowDragMove();
		/**
		 * @brief Starts logical miniwindow mouse capture without requesting a platform mouse grab.
		 */
		void        startMiniWindowMouseCapture();
		/**
		 * @brief Ends logical miniwindow mouse capture and removes temporary event routing.
		 */
		void        stopMiniWindowMouseCapture();
		/**
		 * @brief Clears logical miniwindow capture and every pending captured drag operation.
		 * @return `true` when clearing capture ended an active drag layout policy.
		 */
		[[nodiscard]] bool    clearMiniWindowMouseCaptureState();
		/**
		 * @brief Routes captured miniwindow mouse events from any widget in this view window.
		 * @param watched Object receiving the original event.
		 * @param event Mouse event payload.
		 * @return `true` when the captured event was consumed.
		 */
		bool                  handleCapturedMiniWindowMouseEvent(QObject *watched, const QMouseEvent *event);
		/**
		 * @brief Returns hyperlink currently under global cursor, if any.
		 * @return Hyperlink href under cursor, or empty when none.
		 */
		[[nodiscard]] QString currentHoveredHyperlink() const;
		/**
		 * @brief Applies hovered-hyperlink state and emits change when needed.
		 * @param href Hyperlink href under cursor (or empty).
		 */
		void                  applyHoveredHyperlink(const QString &href);
		/**
		 * @brief Refreshes hovered-hyperlink state from current cursor position.
		 */
		void                  refreshHoveredHyperlinkFromCursor();
		/**
		 * @brief Handles miniwindow mouse-press event.
		 * @param event Mouse event payload.
		 * @param doubleClick `true` when event is a double click.
		 * @param source Source widget.
		 * @return `true` when event is consumed.
		 */
		bool handleMiniWindowMousePress(const QMouseEvent *event, bool doubleClick, const QWidget *source);
		/**
		 * @brief Handles miniwindow mouse-release event.
		 * @param event Mouse event payload.
		 * @param source Source widget.
		 * @return `true` when event is consumed.
		 */
		bool handleMiniWindowMouseRelease(const QMouseEvent *event, const QWidget *source);
		/**
		 * @brief Handles miniwindow mouse-wheel event.
		 * @param event Wheel event payload.
		 * @param source Source widget.
		 * @return `true` when event is consumed.
		 */
		bool handleMiniWindowWheel(const QWheelEvent *event, const QWidget *source) const;
		/**
		 * @brief Handles synthetic mouse-leave for miniwindow layer.
		 * @param reportedPosition Position exposed to view snapshots and mouse-moved callbacks.
		 * @return `true` when leave event handling changed hover/capture state.
		 */
		bool handleMiniWindowMouseLeave(const QPoint &reportedPosition = QPoint(-1, -1));
		/**
		 * @brief Invokes hotspot callback function for window/plugin.
		 * @param window Target miniwindow.
		 * @param hotspotId Hotspot identifier.
		 * @param callbackName Callback function name.
		 * @param flags Callback mouse/keyboard flags.
		 * @param queueWhenCallbackLaneBusy Queue instead of synchronously waiting when the callback lane is busy.
		 */
		void callHotspotCallback(const MiniWindow *window, const QString &hotspotId,
		                         const QString &callbackName, int flags,
		                         bool queueWhenCallbackLaneBusy = false) const;
		/**
		 * @brief Clears currently applied hotspot cursor override.
		 */
		void clearHotspotCursor();
		/**
		 * @brief Applies cursor to output surface.
		 * @param cursor Cursor to apply, or `nullptr` to clear override.
		 */
		void applyOutputCursor(const QCursor *cursor);
		/**
		 * @brief Cancels mouse-over state for hotspot/window.
		 * @param window Miniwindow to clear hover state from.
		 * @param hotspotId Hovered hotspot identifier.
		 * @return `true` when a Lua cancellation callback was dispatched.
		 */
		bool cancelMouseOver(MiniWindow *window, QString hotspotId);
		/**
		 * @brief Computes MFC-compatible mouse flags for hotspot callbacks.
		 * @param event Mouse event payload.
		 * @param doubleClick `true` when event is a double click.
		 * @param baseFlags Base flags to merge.
		 * @return Combined MFC-compatible mouse flags.
		 */
		static int computeMiniWindowMouseFlags(const QMouseEvent *event, bool doubleClick, int baseFlags);
		/**
		 * @brief Applies cursor for currently hovered hotspot.
		 * @param window Hovered miniwindow.
		 * @param hotspotId Hovered hotspot id.
		 */
		void       updateHotspotCursor(MiniWindow *window, const QString &hotspotId);
		/**
		 * @brief Returns hotspot tooltip start delay.
		 * @return Tooltip start delay in milliseconds.
		 */
		[[nodiscard]] int tooltipStartDelayMs() const;
		/**
		 * @brief Returns hotspot tooltip visible duration.
		 * @return Tooltip visible duration in milliseconds.
		 */
		[[nodiscard]] int tooltipVisibleDurationMs() const;
		/**
		 * @brief Schedules tooltip display for hotspot.
		 * @param hotspotId Hotspot identifier.
		 * @param tooltipText Tooltip text.
		 * @param globalPos Tooltip anchor position in global coordinates.
		 */
		void              scheduleHotspotTooltip(const QString &hotspotId, const QString &tooltipText,
		                                         const QPoint &globalPos);
		void scheduleMiniWindowHotspotTooltip(const MiniWindow &window, const QString &hotspotId,
		                                      const MiniWindowHotspot &hotspot, const QString &tooltipText,
		                                      const QPoint &globalPos);
		/** Schedules a tooltip with optional miniwindow hotspot ownership. */
		void scheduleHotspotTooltipOwned(const QString &hotspotId, const QString &tooltipText,
		                                 const QPoint &globalPos, const QString &windowName,
		                                 quint64 instanceId);
		/** Clears view interaction state owned by an invalidated hotspot instance. */
		void invalidateMiniWindowHotspotInteraction(const QString &windowName, const QString &hotspotId,
		                                            quint64 instanceId);
		/** Updates pending or visible tooltip text for an unchanged hotspot instance. */
		void refreshMiniWindowHotspotTooltip(const QString &windowName, const QString &hotspotId,
		                                     quint64 instanceId, const QString &tooltipText);
		/**
		 * @brief Shows previously scheduled hotspot tooltip.
		 */
		void showScheduledHotspotTooltip();
		/**
		 * @brief Clears any pending hotspot tooltip request.
		 */
		void clearPendingHotspotTooltip();
		/**
		 * @brief Hides and releases this view's active process-global hotspot tooltip.
		 */
		void hideActiveHotspotTooltip();
		/**
		 * @brief Updates line-information tooltip from mouse position.
		 * @param watched Widget receiving mouse events.
		 * @param event Mouse event payload.
		 * @param precomputedView Optional resolved output view for the hit-test.
		 * @param precomputedPosInView Optional viewport-local position for @p precomputedView.
		 * @param precomputedHit Optional precomputed native-output hit position.
		 * @param precomputedTextHit Optional precomputed text-hit state for @p precomputedHit.
		 * @param allowCacheBuild `true` to materialize the needed layout range on demand, `false` to
		 *        query only when cache is ready.
		 */
		void updateLineInformationTooltip(const QWidget *watched, const QMouseEvent *event,
		                                  const WrapTextBrowser      *precomputedView      = nullptr,
		                                  const QPoint               *precomputedPosInView = nullptr,
		                                  const NativeOutputPosition *precomputedHit       = nullptr,
		                                  const bool                 *precomputedTextHit   = nullptr,
		                                  bool                        allowCacheBuild      = true);
		/**
		 * @brief Computes line fade opacity for timestamp at one paint time.
		 * @param when Line timestamp.
		 * @param now Shared paint timestamp.
		 * @return Opacity in range `[0.0, 1.0]`.
		 */
		[[nodiscard]] double lineOpacityForTimestamp(const QDateTime &when, const QDateTime &now) const;
		/**
		 * @brief Recomputes whether fade rendering is enabled and updates its repaint schedule.
		 */
		void                 updateFadeEnabledState();
		/**
		 * @brief Lazily creates the fade repaint timer.
		 * @return Fade repaint timer.
		 */
		QTimer              *ensureFadeTimer() const;
		/**
		 * @brief Builds display text/spans from stored line entry.
		 * @param entry Source line entry.
		 * @param previousLineTime Timestamp of previous line.
		 * @param displayText Output rendered text.
		 * @param displaySpans Output rendered style spans.
		 */
		void buildDisplayLine(const WorldRuntime::LineEntry &entry, const QDateTime &previousLineTime,
		                      QString &displayText, QVector<WorldRuntime::StyleSpan> &displaySpans) const;
		/**
		 * @brief Cached timestamp prefix settings for one line category.
		 */
		struct TimestampRenderSettings
		{
				QString preamble;
				QColor  fore;
				QColor  back;
				bool    enabled{false};
		};
		/**
		 * @brief Refreshes cached timestamp prefix settings from runtime attributes.
		 */
		void refreshTimestampRenderSettings();
		/**
		 * @brief Resolves default output span colors from cached runtime/palette state.
		 * @param fore Output foreground color.
		 * @param back Output background color.
		 */
		void outputDefaultSpanColours(QColor &fore, QColor &back) const;
		/**
		 * @brief Queues draw-output-window notification callback.
		 */
		void requestDrawOutputWindowNotification(bool preserveDuringCallbackSuppression = false);
		/**
		 * @brief Queues a pending draw callback when callback and presentation state permit it.
		 */
		void schedulePendingDrawOutputWindowNotification();
		/**
		 * @brief Dispatches a pending draw callback after all presentation prerequisites complete.
		 */
		void dispatchPendingDrawOutputWindowNotification();
		/**
		 * @brief Queues coalesced input wrap/height/caret viewport synchronization.
		 */
		void requestInputViewportSync();
		/**
		 * @brief Queues world-output-resized notification callback.
		 */
		void requestWorldOutputResizedNotification();
		/**
		 * @brief Fires draw-output-window notification callback.
		 */
		void notifyDrawOutputWindow();
		void appendStandaloneOutputEntry(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
		                                 bool hardReturn, int flags, const QDateTime &time);
		/**
		 * @brief Commits pending inline-input separator both in runtime state and output view.
		 *
		 * This keeps synthetic line breaks (inserted before subsequent output/input after
		 * keep-on-same-line echo) reproducible when output is rebuilt from runtime lines.
		 */
		void commitPendingInlineInputBreak();

		struct PendingOutput
		{
				QString                          text;
				bool                             newLine{false};
				int                              flags{WorldRuntime::LineOutput};
				QVector<WorldRuntime::StyleSpan> spans;
				bool                             injectBreakBeforeRender{false};
		};
		struct MiniWindowPaintState
		{
				quint64 runtimeId{0};
				quint64 surfaceRevision{0};
				QRect   bounds;
				QRect   drawRect;
				qint64  sourceKey{0};
				QRgb    transparentKey{0};
				int     position{0};
				int     zOrder{0};
				bool    absoluteLocation{false};
				bool    underneath{false};
				bool    transparent{false};
				bool    scaled{false};
				bool    tiled{false};

				/** @brief Compares the complete painted surface identity and placement.
				 * @param other Surface state to compare.
				 * @return Whether both states describe the same drawing.
				 */
				bool    operator==(const MiniWindowPaintState &other) const = default;
		};
		struct MiniWindowPaintBoundsSnapshot
		{
				QHash<QString, MiniWindowPaintState> windows;
				QVector<QString>                     order;
				QSize                                clientSize;
				QSize                                ownerSize;
				qint64                               backgroundImageKey{0};
				qint64                               foregroundImageKey{0};
				int                                  backgroundImageMode{0};
				int                                  foregroundImageMode{0};
				qreal                                devicePixelRatio{1.0};
				bool                                 interactive{false};
				bool                                 bleedBackground{false};
				bool                                 opaqueBleedBackground{false};
				QRgb                                 foregroundBaseColour{0};
				/** @brief Compares surface identities and all shared composition settings.
				 * @param other Composition state to compare.
				 * @return Whether the cached visibility plan remains applicable.
				 */
				bool operator==(const MiniWindowPaintBoundsSnapshot &other) const = default;
		};
		/** @brief Caches source-pixel coverage and its current placement without retaining source images. */
		struct NativeSurfaceCoverageCache
		{
				qint64              sourceKey{0};
				std::optional<QRgb> colourKey;
				QRegion             sourceCoverage;
				QRegion             sourceOpaque;
				bool                sourceFullyOpaque{false};
				QRect               drawRect;
				QRect               clientRect;
				qreal               sourceRatio{0.0};
				qreal               displayRatio{0.0};
				bool                scaled{false};
				bool                tiled{false};
				bool                placementValid{false};
				QRegion             coverage;
				QRegion             opaque;
		};
		/** @brief Records one miniwindow's visible contribution in painter order. */
		struct NativeMiniWindowPaintEntry
		{
				QString name;
				quint64 runtimeId{0};
				bool    underneath{false};
				QRegion visible;
		};
		/** @brief Owns the per-view visibility plan shared by scrolling and all composition passes. */
		struct NativeOutputPaintPlan
		{
				MiniWindowPaintBoundsSnapshot       state;
				QVector<NativeMiniWindowPaintEntry> windows;
				QRegion                             foregroundOpaque;
				QRegion                             foregroundImageVisible;
				QRegion                             foregroundBaseVisible;
				QRegion                             underlayOpaque;
				QRegion                             backgroundImageVisible;
				QRegion                             backgroundImageOpaque;
				QRegion                             stationaryForeground;
				QRegion                             stationaryBackground;
				QRegion                             baseVisible;
				bool                                valid{false};
		};
		/**
		 * @brief Updates cached source coverage and placement for an image.
		 * @param cache Per-view source and placement cache.
		 * @param source Current source image, borrowed for this call only.
		 * @param drawRect Unclipped drawing rectangle in output-stack coordinates.
		 * @param scaled Whether drawing explicitly scales the source into drawRect.
		 * @param tiled Whether drawing repeats the source across the client rectangle.
		 * @param colourKey Optional RGB color treated as transparent.
		 */
		void updateNativeSurfaceCoverage(NativeSurfaceCoverageCache &cache, const QImage &source,
		                                 const QRect &drawRect, bool scaled, bool tiled,
		                                 std::optional<QRgb> colourKey = std::nullopt) const;
		/** @brief Publishes queued miniwindow layout and damage before choosing pixels to reuse. */
		void synchronizePendingMiniWindowPresentation();
		/** @brief Prepares the current view's coverage caches and ordered visibility plan. */
		void prepareNativeOutputPaintPlan() const;
		/**
		 * @brief Builds ordered visibility from the supplied surface identities and placements.
		 * @param state Current composition metadata.
		 * @return Complete plan with coverage caches updated for the supplied state.
		 */
		[[nodiscard]] NativeOutputPaintPlan
		buildNativeOutputPaintPlan(const MiniWindowPaintBoundsSnapshot &state) const;
		/**
		 * @brief Captures miniwindow paint bounds for dirty-rect native repainting.
		 * @return Current miniwindow layer bounds and global-image identity.
		 */
		[[nodiscard]] MiniWindowPaintBoundsSnapshot miniWindowPaintBoundsSnapshot() const;

		WrapTextBrowser                            *m_output{nullptr};
		WrapTextBrowser                            *m_liveOutput{nullptr};
		InputTextEdit                              *m_input{nullptr};
		/**
		 * @brief Returns currently active output view (live/split).
		 * @return Active output view pointer.
		 */
		[[nodiscard]] WrapTextBrowser              *activeOutputView() const;
		/**
		 * @brief Rebuilds miniwindow backing stores when the view DPR changes.
		 */
		void                                        syncMiniWindowDevicePixelRatio() const;
		QSplitter                                  *m_splitter{nullptr};
		QSplitter                                  *m_outputSplitter{nullptr};
		QWidget                                    *m_outputContainer{nullptr};
		QWidget                                    *m_outputStack{nullptr};
		QWidget                                    *m_nativeOutputCanvas{nullptr};
		QScrollBar                                 *m_outputScrollBar{nullptr};
		bool                                        m_outputScrollBarWanted{true};
		bool                                        m_outputPresentationExposed{true};
		mutable bool                                m_outputPresentationRepaintDeferred{false};
		mutable NativeOutputScrollState             m_nativePrimaryScrollState;
		mutable NativeOutputScrollState             m_nativeLiveScrollState;
		mutable bool                                m_nativeScrollSyncInPaint{false};
		mutable bool                                m_nativeOutputRepaintQueued{false};
		mutable bool                                m_nativeOutputRepaintAll{false};
		mutable QRegion                             m_nativeOutputRepaintRegion;
		SemanticOutputRepaint              m_pendingSemanticOutputRepaint{SemanticOutputRepaint::None};
		int                                m_drawCallbackCompletionsPending{0};
		mutable NativeOutputPanePaintState m_nativePrimaryPaintState;
		mutable NativeOutputPanePaintState m_nativeLivePaintState;
		mutable NativeOutputPanePaintState m_nativeOutputScrollBlitTargetState;
		/** @brief Constant-size description of unpresented tail changes in current render coordinates. */
		struct NativeOutputScrollChanges
		{
				quint64 fromRevision{0};
				quint64 revision{0};
				int     lineCount{0};
				int     firstDirtyLine{0};
		};
		mutable NativeOutputScrollChanges                    m_nativeOutputScrollChanges;
		mutable bool                                         m_nativeOutputScrollBlitPending{false};
		mutable QRegion                                      m_nativeOutputScrollBlitRepaintRegion;
		mutable QHash<QString, NativeSurfaceCoverageCache>   m_nativeMiniWindowCoverage;
		mutable NativeSurfaceCoverageCache                   m_nativeForegroundImageCoverage;
		mutable NativeSurfaceCoverageCache                   m_nativeBackgroundImageCoverage;
		mutable NativeOutputPaintPlan                        m_nativeOutputPaintPlan;
		bool                                                 m_synchronizingMiniWindowPresentation{false};
		mutable bool                                         m_preparingNativeOutputPaintPlan{false};
		mutable bool                                         m_nativeOutputCompositionActive{false};
		mutable bool                                         m_miniWindowPaintBoundsValid{false};
		mutable MiniWindowPaintBoundsSnapshot                m_miniWindowPaintBounds;
		mutable QRegion                                      m_pendingMiniWindowUnderlayDirtyRegion;
		mutable QRegion                                      m_pendingMiniWindowOverlayDirtyRegion;
		mutable std::optional<WrapMarginReservationCacheKey> m_wrapMarginReservationCacheKey;
		mutable int                                          m_wrapMarginReservationPixels{0};
		QSize                                                m_lastQueuedOutputClientSize;
		bool                                                 m_lastQueuedOutputClientSizeValid{false};
		bool                                                 m_nawsOutputGeometryEstablished{false};
		std::shared_ptr<WorldOutputRenderModel>              m_nativeRenderModel;
		bool                                                 m_outputProjectionActive{false};
		NativeOutputProjectionState                         *m_outputProjectionState{nullptr};
		mutable int                                          m_accessibleOutputCharacterCount{-1};
		mutable quint64                                      m_accessibleOutputRevision{0};
		mutable QMudAccessibleTextUtils::LineOffsetIndex     m_accessibleOutputLineIndex;
		mutable quint64                                      m_accessibleOutputLineIndexRevision{0};
		mutable bool                                         m_accessibleOutputLineIndexValid{false};
		mutable QVector<PendingAccessibleOutputTextEdit>     m_accessibleOutputPendingTextEdits;
		mutable bool                                         m_accessibleOutputPendingTailAppend{false};
		mutable QString                                      m_accessibleOutputLastAnnouncedPartialText;
		mutable bool                                         m_accessibleOutputLiveEventsSuppressed{false};
		mutable bool                                         m_accessibleOutputReviewActive{false};
		mutable AccessibleOutputReviewTargetKind             m_accessibleOutputReviewTargetKind{
		    AccessibleOutputReviewTargetKind::None};
		mutable int                          m_accessibleOutputReviewLastNotifiedCursorOffset{-1};
		mutable int                          m_accessibleOutputReviewLastNotifiedScrollValue{-1};
		mutable std::optional<OutputKeyboardReview> m_outputKeyboardReview;
		mutable int                          m_nativeRenderCacheFullRebuilds{0};
		mutable int                          m_nativeRenderCacheSoftRebuilds{0};
		mutable int                          m_nativeRenderCacheIncrementalUpdates{0};
		mutable int                          m_nativeRenderCacheTrimDrops{0};
		mutable int                          m_nativeRenderCacheRebuildReasonCacheInvalid{0};
		mutable int                          m_nativeRenderCacheRebuildReasonRuntimeDisjoint{0};
		mutable int                          m_nativeRenderCacheRebuildReasonNonContigNoOverlap{0};
		mutable int                          m_nativeRenderCacheRebuildReasonRestitchFailure{0};
		mutable int                          m_nativeRenderCacheRebuildReasonAppendIndex{0};
		mutable int                          m_nativeRangeRestitchDiagCount{0};
		mutable int                          m_nativeRangeRestitchDiagMinStart{-1};
		mutable int                          m_nativeRangeRestitchDiagRebuiltTotal{0};
		mutable int                          m_nativeRangeRestitchDiagRebuiltMax{0};
		mutable int                          m_nativeRangeRestitchDiagDroppedTotal{0};
		mutable int                          m_nativeRangeRestitchDiagDroppedMax{0};
		mutable NativeAppendDiagnosticBucket m_nativeTailAppendDiag;
		mutable NativeAppendDiagnosticBucket m_nativeNonContiguousTailAppendDiag;
		mutable NativeAppendDiagnosticBucket m_nativeHeadTrimAppendDiag;
		mutable NativeAppendDiagnosticBucket m_nativeTailRestitchAppendDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRangeRestitchAppendDiag;
		mutable NativeAppendDiagnosticBucket m_nativeSoftCacheInvalidDiag;
		mutable NativeAppendDiagnosticBucket m_nativeSoftRuntimeDisjointDiag;
		mutable NativeAppendDiagnosticBucket m_nativeSoftNonContiguousNoOverlapDiag;
		mutable NativeAppendDiagnosticBucket m_nativeSoftRestitchFailureDiag;
		mutable NativeAppendDiagnosticBucket m_nativeSoftAppendStartOutOfRangeDiag;
		mutable NativeAppendDiagnosticBucket m_nativeFullRebuildAppendDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailRangeHeadTrimDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailRangeEmptyDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailRangeDropMissDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailRangeAppendNoChangeDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailLineHiddenOrOpenDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailLineRenderMissDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailLineCompositeDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailTailIndexMissDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailTailAppendNoChangeDiag;
		mutable NativeAppendDiagnosticBucket m_nativeRestitchFailHeadTrimDiag;
		mutable quint64                      m_nativeSplitTopHeadTrimPixelsRevision{0};
		mutable int                          m_nativeSplitTopHeadTrimPixels{0};
		mutable int                          m_nativeSplitTopHeadTrimLines{0};
		mutable quint64                      m_nativeSplitTopHeadTrimAdjustedRevision{0};
		mutable quint64                      m_nativeSplitTopHeadTrimCapturedRevision{0};
		mutable NativeViewportAnchor         m_nativePrimaryViewportAnchor;
		mutable PagedIndexedRingBuffer<NativeLayoutSlot>       m_nativeLayoutSlots;
		mutable QCache<NativeExactLayoutCacheKey, QTextLayout> m_nativeExactLayoutCache{
		    kNativeExactLayoutCacheLimit};
		mutable NativeLayoutHeightIndex            m_nativeLayoutHeightIndex;
		mutable int                                m_nativeLayoutExactPrefixCount{0};
		mutable bool                               m_nativeLayoutCacheValid{false};
		mutable int                                m_nativeLayoutCachedWrapWidth{0};
		mutable int                                m_nativeLayoutCachedLocalWrapWidth{0};
		mutable int                                m_nativeLayoutCachedLineSpacing{0};
		mutable quint64                            m_nativeLayoutCachedStyleKey{0};
		mutable NativeRowAdvance                   m_nativeLayoutCachedRowAdvance;
		mutable QFont                              m_nativeLayoutCachedFont;
		mutable quint64                            m_nativeLayoutCachedContentSalt{0};
		mutable quint64                            m_nativeLayoutCachedRenderRevision{0};
		mutable quint64                            m_nativeConsumedRenderRevision{0};
		mutable int                                m_nativeLayoutCacheResets{0};
		mutable quint64                            m_nativeLayoutMetadataRefreshes{0};
		mutable quint64                            m_nativeLayoutContentSaltComputations{0};
		mutable int                                m_nativeLayoutRowMeasurements{0};
		mutable int                                m_nativeExactLayoutSnapshotCaptures{0};
		mutable int                                m_nativeExactLayoutSnapshotRestores{0};
		IndexedRingBuffer<WorldRuntime::LineEntry> m_nativeStandaloneOutputLines;
		qint64                                     m_nativeStandaloneNextLineNumber{1};
		bool                                       m_wrapInput{false};
		int                                        m_inputPixelOffset{0};
		WorldRuntime                              *m_runtime{nullptr};
		QMetaObject::Connection                    m_runtimeOutputConnection;
		QMetaObject::Connection                    m_runtimeStyledOutputConnection;
		QVector<QMetaObject::Connection>           m_runtimePresentationConnections;
		/** Whether this view is counted as a render-delta observer by its bound runtime. */
		bool                                       m_runtimeRenderDeltaObserverRegistered{false};
		bool                                       m_runtimeObserver{false};
		bool                                       m_commandInteractionEnabled{true};
		QFont                                      m_defaultOutputFont;
		QFont                                      m_defaultInputFont;
		bool                                       m_displayMyInput{false};
		bool                                       m_escapeDeletesInput{false};
		bool                                       m_saveDeletedCommand{false};
		int                                        m_partialSaveCharacterThreshold{10};
		bool                                       m_confirmOnPaste{false};
		bool                                       m_ctrlBackspaceDeletesLastWord{false};
		bool                                       m_arrowsChangeHistory{false};
		bool                                       m_arrowKeysWrap{false};
		bool                                       m_arrowRecallsPartial{false};
		bool                                       m_altArrowRecallsPartial{false};
		bool                                       m_ctrlZGoesToEndOfBuffer{false};
		bool                                       m_ctrlPGoesToPreviousCommand{false};
		bool                                       m_ctrlNGoesToNextCommand{false};
		QList<QKeySequence>                        m_commandOptionNextShortcuts;
		QList<QKeySequence>                        m_commandOptionPreviousShortcuts;
		QList<QKeySequence>                        m_commandOptionBufferEndShortcuts;
		QList<QKeySequence>                        m_nextCommandShortcuts;
		QList<QKeySequence>                        m_previousCommandShortcuts;
		QList<QKeySequence>                        m_displayStartShortcuts;
		QList<QKeySequence>                        m_displayPageUpShortcuts;
		QList<QKeySequence>                        m_displayPageDownShortcuts;
		QList<QKeySequence>                        m_displayEndShortcuts;
		QList<QKeySequence>                        m_displayLineUpShortcuts;
		QList<QKeySequence>                        m_displayLineDownShortcuts;
		QList<QKeySequence>                        m_outputSplitStartShortcuts;
		QList<QKeySequence>                        m_outputSplitEndShortcuts;
		QList<QKeySequence>                        m_recallLastWordShortcuts;
		QList<QKeySequence>                        m_customShortcuts;
		std::array<OutputReviewBindings, static_cast<std::size_t>(OutputReviewAction::Count)>
		                                           m_outputReviewBindings;
		bool                                       m_confirmBeforeReplacingTyping{false};
		bool                                       m_doubleClickInserts{false};
		bool                                       m_doubleClickSends{false};
		bool                                       m_showBold{true};
		bool                                       m_showItalic{true};
		bool                                       m_showUnderline{true};
		bool                                       m_alternativeInverse{false};
		bool                                       m_lineInformation{false};
		int                                        m_lineSpacing{0};
		bool                                       m_lowerCaseTabCompletion{false};
		bool                                       m_tabCompletionExcludesSymbolPrefix{true};
		bool                                       m_tabCompletionExcludesSymbolSuffix{true};
		bool                                       m_tabCompletionSpace{false};
		bool                                       m_autoRepeat{false};
		bool                                       m_keepCommandsOnSameLine{false};
		bool                                       m_noEchoOff{false};
		bool                                       m_echoForceTerminatesPartialPrompts{false};
		bool                                       m_noEcho{false};
		bool                                       m_alwaysRecordCommandHistory{false};
		bool                                       m_hyperlinkAddsToCommandHistory{false};
		bool                                       m_inputChanged{false};
		bool                                       m_settingText{false};
		bool                                       m_notifyingPluginCommandChanged{false};
		bool                                       m_frozen{false};
		bool                                       m_autoPause{false};
		const WorldViewGlobalSettings             *m_globalViewSettings{nullptr};
		WorldViewGlobalSettings                    m_localGlobalViewSettings;
		QMetaObject::Connection                    m_globalViewSettingsConnection;
		bool                                       m_autoResizeCommandWindow{false};
		int                                        m_autoResizeMinimumLines{1};
		int                                        m_autoResizeMaximumLines{20};
		int                                        m_tabCompletionLines{200};
		QString                                    m_tabCompletionDefaults;
		QString                                    m_tabCompletionCycleTargetLower;
		int                                        m_tabCompletionCycleStartColumn{-1};
		int                                        m_tabCompletionCycleEndColumn{-1};
		int                                        m_tabCompletionCycleLastSource{-2};
		bool                                       m_tabCompletionCycleActive{false};
		QSet<QString>                              m_tabCompletionCycleSeenCompletions;
		int                                        m_fadeOutputBufferAfterSeconds{0};
		int                                        m_fadeOutputOpacityPercent{100};
		int                                        m_fadeOutputSeconds{1};
		mutable QTimer                            *m_fadeTimer{nullptr};
		bool                                       m_fadeEnabled{false};
		QDateTime                                  m_timeFadeCancelled;
		bool                                       m_breakBeforeNextServerOutput{false};
		bool                                       m_keepPauseAtBottom{false};
		bool                                       m_userScrollAction{false};
		int                                        m_lastGoToLine{1};
		bool                                       m_defaultInputHeightApplied{false};
		bool                                       m_scrollbackSplitActive{false};
		int                                        m_splitViewDividerWidth{kDefaultSplitViewDividerWidth};
		int                     m_splitViewLivePaneRatio{QMudSplitView::kDefaultLivePaneRatio};
		bool                    m_splitViewLivePaneRatioDirty{false};
		bool                    m_applyingScrollbackSplitRatio{false};
		int                     m_wrapColumn{0};
		int                     m_historyLimit{0};
		bool                    m_useCustomLinkColour{false};
		bool                    m_underlineHyperlinks{true};
		QColor                  m_hyperlinkColour;
		QColor                  m_outputBackground;
		QColor                  m_outputTextColour;
		TimestampRenderSettings m_outputTimestampRenderSettings;
		TimestampRenderSettings m_inputTimestampRenderSettings;
		TimestampRenderSettings m_notesTimestampRenderSettings;
		int                     m_historyIndex{-1};
		int                     m_partialIndex{-1};
		QString                 m_partialCommand;
		QString                 m_lastCommand;
		QVector<QString>        m_history;
		QVector<PendingOutput>  m_pendingOutput;
		bool                    m_flushingPending{false};
		bool                    m_hasPartialOutput{false};
		int                     m_partialOutputStart{0};
		int                     m_partialOutputLength{0};
		struct OutputFindState;
		QScopedPointer<OutputFindState>         m_outputFind;
		QScopedPointer<CommandHistoryFindState> m_commandHistoryFind;
		QString                                 m_hoverWindowName;
		QString                                 m_capturedWindowName;
		QString                                 m_geometryConstrainedMiniWindowName;
		QString                                 m_tooltipHotspot;
		QString                                 m_pendingTooltipHotspot;
		QString                                 m_pendingTooltipWindowName;
		quint64                                 m_pendingTooltipHotspotInstanceId{0};
		QString                                 m_pendingTooltipText;
		QPoint                                  m_pendingTooltipGlobalPos;
		QString                                 m_activeTooltipText;
		QString                                 m_activeTooltipWindowName;
		quint64                                 m_activeTooltipHotspotInstanceId{0};
		QPoint                                  m_activeTooltipGlobalPos;
		QPoint                                  m_capturedMiniWindowPressLocal;
		QPoint                                  m_pendingCapturedMiniWindowDragMoveLocal;
		QTimer                                 *m_tooltipTimer{nullptr};
		bool                                    m_anchorHoverActive{false};
		QString                                 m_hoveredHyperlinkHref;
		QTimer                                 *m_hyperlinkActivationTimer{nullptr};
		QTimer                                 *m_selectionAutoScrollTimer{nullptr};
		QString                                 m_pendingHyperlinkActivationHref;
		mutable NativeOutputSelectionState      m_nativeOutputSelection;
		NativeOutputWordSelectionCandidate      m_nativeOutputWordSelectionCandidate;
		QElapsedTimer                           m_nativeOutputTripleClickTimer;
		WrapTextBrowser                        *m_nativeOutputTripleClickView{nullptr};
		QPoint                                  m_nativeOutputTripleClickGlobalPosition;
		mutable int                             m_nativeSelectionPendingHeadTrimLines{0};
		bool                                    m_mouseCaptured{false};
		bool                                    m_capturedMiniWindowDragActive{false};
		bool                                    m_miniWindowCaptureEventFilterInstalled{false};
		bool                                    m_hasCapturedMiniWindowPressLocal{false};
		bool                                    m_hasPendingCapturedMiniWindowDragMove{false};
		bool                                    m_capturedMiniWindowDragMoveDrainQueued{false};
		quint64                                 m_miniWindowCaptureGeneration{0};
		bool                                    m_hasOutputSelection{false};
		WrapTextBrowser                        *m_lastOutputSelectionView{nullptr};
		int                                     m_lastSelectionStartLine{0};
		int                                     m_lastSelectionStartColumn{0};
		int                                     m_lastSelectionEndLine{0};
		int                                     m_lastSelectionEndColumn{0};
		QPoint                                  m_lastMousePos;
		bool                                    m_hasLastMousePos{false};
		bool                                    m_windowAddHotspotReentryBlockedForMouseDispatch{false};
		bool                                    m_hasAppliedOutputCursor{false};
		QCursor                                 m_appliedOutputCursor;
		bool                                    m_drawNotifyQueued{false};
		bool                                    m_drawOutputWindowCallbackActive{false};
		bool                                    m_drawCallbackOutputPresentationSuppressed{false};
		bool                                    m_drawViewportNotificationPending{false};
		quint64                                 m_drawNotificationBindingGeneration{0};
		quint64                                 m_drawPresentationSuppressionGeneration{0};
		bool                                    m_inputViewportSyncQueued{false};
		mutable int                             m_autoResizeInputDocRevision{-1};
		mutable int                             m_autoResizeInputBlockCount{0};
		mutable int                             m_autoResizeInputViewportWidth{-1};
		mutable int                             m_autoResizeInputAppliedLines{1};
		mutable int                             m_autoResizeLastMinLines{1};
		mutable int                             m_autoResizeLastMaxLines{20};
		mutable bool                            m_autoResizeLastWrapInput{false};
		mutable int                             m_autoResizeLastWrapColumn{0};
		mutable int                             m_autoResizeLastInputPixelOffset{0};
		bool                                    m_worldOutputResizedQueued{false};
		bool                                    m_wrapMarginUpdateQueued{false};
		MiniWindowChangeEffects                 m_pendingMiniWindowPresentationEffects;
		quint64                                 m_miniWindowPresentationUpdateGeneration{0};
		bool                                    m_appliedMiniWindowScalerDisabled{false};
		bool                                    m_nativeRuntimeOutputPresentationQueued{false};
		bool                                    m_nativeRuntimeOutputPresentationNeedsLayoutSync{false};
		bool                                    m_nativeRuntimeOutputPresentationFollowTail{false};
		bool                                    m_nativeRuntimeOutputPresentationDeferredUntilBatchEnd{false};
		bool                                    m_readyOutputPresentationPending{false};
		bool                                    m_readyIncomingMiniWindowPresentation{false};
		bool                                    m_readyOutputPresentationNeedsLayout{false};
		bool                                    m_readyOutputPresentationFollowTail{false};
		bool                                    m_materializingOutputPresentation{false};
		bool                                    m_presentingCompletedOutput{false};
		mutable bool                            m_forceOutputPresentation{false};
		bool                                    m_incomingOutputCheckpoint{false};
		mutable int                             m_incomingCheckpointFirstExcludedIndex{-1};
		bool                                    m_forceMiniWindowPresentationPending{false};
		quint64                                 m_presentedIncomingReadyRevision{0};
		quint64                                 m_eligibleIncomingOutputRevision{0};
		quint64                                 m_eligibleIncomingDrawRevision{0};
		quint64                                 m_presentedIncomingDrawRevision{0};
		quint64                                 m_nativeOutputPresentationBindingGeneration{0};
		int                                     m_runtimeOutputMutationBatchDepth{0};
		bool    m_runtimeOutputMutationBatchSuppressesDrawNotifications{false};
		bool    m_runtimeOutputMutationBatchNeedsRebuild{false};
		bool    m_runtimeBatchPartialClearPending{false};
		bool    m_runtimeBatchHasCompletedPartial{false};
		quint64 m_runtimeBatchCompletedPartialRevision{0};
		qint64  m_runtimeBatchCompletedPartialLineNumber{0};
		quint64 m_nextLocalPartialOutputRevision{1};
		bool    m_destroying{false};
		int     m_wheelAngleRemainderY{0};
		bool    m_keypadRepeatArmed{false};
		int     m_keypadRepeatQtKey{0};
		bool    m_keypadRepeatCtrl{false};
		/**
		 * @brief Snapshot of global default fonts used to detect effective view-setting changes.
		 */
		struct RuntimeDefaultFontSnapshot
		{
				QString inputFontName;
				int     inputFontHeight{0};
				int     inputFontWeight{0};
				int     inputFontItalic{0};
				int     inputFontCharset{0};
				QString outputFontName;
				int     outputFontHeight{0};
				int     outputFontCharset{0};
		};

		bool                       m_hasRuntimeSettingsSnapshot{false};
		QMap<QString, QString>     m_lastRuntimeSettingsAttributes;
		QMap<QString, QString>     m_lastRuntimeSettingsMultilineAttributes;
		RuntimeDefaultFontSnapshot m_lastRuntimeDefaultFontSnapshot;
};

#endif // QMUD_WORLDVIEW_H

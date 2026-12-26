/*
 * QMud Project
 * Copyright (c) 2026 Panagiotis Kalogiratos (Nodens)
 *
 * File: WorldView.cpp
 * Role: World output-view rendering and interaction implementation, including text painting, selection, and viewport
 * behavior.
 */

#include "WorldView.h"
#include <QBitmap>

#include "AcceleratorUtils.h"
#include "AccessibleTextUtils.h"
#include "AppController.h"
#include "Environment.h"
#include "FontUtils.h"
#include "HyperlinkActionUtils.h"
#include "MainFrame.h"
#include "MainWindowHost.h"
#include "MainWindowHostResolver.h"
#include "MiniWindowUtils.h"
#include "ShortcutPreferenceUtils.h"
#include "Version.h"
#include "WorldOptions.h"
#include "WorldRuntime.h"
#include "dialogs/CommandHistoryDialog.h"
#include "dialogs/FindDialog.h"
#include "scripting/ScriptingErrors.h"

#include <QAbstractScrollArea>
// ReSharper disable once CppUnusedIncludeDirective
#include <QAbstractTextDocumentLayout>
// ReSharper disable once CppUnusedIncludeDirective
#include <QAccessible>
#include <QAccessibleWidget>
#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QColor>
#include <QCoreApplication>
#include <QCursor>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QWindow>
// ReSharper disable once CppUnusedIncludeDirective
#include <QInputMethodEvent>
// ReSharper disable once CppUnusedIncludeDirective
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
// ReSharper disable once CppUnusedIncludeDirective
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
// ReSharper disable once CppUnusedIncludeDirective
#include <QSplitter>
#include <QSplitterHandle>
// ReSharper disable once CppUnusedIncludeDirective
#include <QStringList>
#include <QStringView>
// ReSharper disable once CppUnusedIncludeDirective
#include <QStyle>
#include <QStyleHints>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>
#include <QToolTip>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <ranges>
#include <utility>

namespace
{
	constexpr const char *kWorldOutputAccessibleProperty = "qmud_world_output_widget";
	WorldView            *g_activeHotspotTooltipOwner{nullptr};

	bool                  isPhysicalOutputNavigationKey(const QKeyEvent *event)
	{
		if (!event)
			return false;

		switch (event->key())
		{
		case Qt::Key_PageUp:
		case Qt::Key_PageDown:
		case Qt::Key_Up:
		case Qt::Key_Down:
		case Qt::Key_Home:
		case Qt::Key_End:
			return true;
		default:
			return false;
		}
	}

	int sizeToInt(const qsizetype value)
	{
		constexpr qsizetype kMin = 0;
		constexpr qsizetype kMax = std::numeric_limits<int>::max();
		return static_cast<int>(qBound(kMin, value, kMax));
	}

	bool isTabCompletionSymbol(const QChar character)
	{
		static const QString symbols = QStringLiteral("!@#$%^&*()_+-=[]{};:\"',./<>?`~\\|");
		return symbols.contains(character);
	}

	int saturatedAccessibleAdd(const int value, const int amount)
	{
		if (amount <= 0)
			return value;
		constexpr int kMax = std::numeric_limits<int>::max();
		if (value >= kMax - amount)
			return kMax;
		return value + amount;
	}

	QString trimLeadingAnnouncementBreaks(QString text)
	{
		while (!text.isEmpty() && (text.front() == QLatin1Char('\n') || text.front() == QLatin1Char('\r')))
			text.remove(0, 1);
		return text;
	}

	void appendValidRepaintRect(QRect &target, const QRect &rect)
	{
		if (!rect.isValid())
			return;
		target = target.isValid() ? target.united(rect) : rect;
	}

	QVector<int> prefixTableForText(const QString &text)
	{
		QVector<int> table(text.size(), 0);
		for (int i = 1; i < text.size(); ++i)
		{
			int candidate = table.at(i - 1);
			while (candidate > 0 && text.at(i) != text.at(candidate))
				candidate = table.at(candidate - 1);
			if (text.at(i) == text.at(candidate))
				++candidate;
			table[i] = candidate;
		}
		return table;
	}

	QString accessibleAnnouncementDelta(const QString &previousText, const QString &currentText)
	{
		if (previousText.isEmpty() || currentText.isEmpty() || previousText == currentText)
			return {};
		if (currentText.startsWith(previousText))
			return trimLeadingAnnouncementBreaks(currentText.mid(previousText.size()));

		const QVector<int> prefixTable = prefixTableForText(currentText);
		int                overlap     = 0;
		for (const QChar ch : previousText)
		{
			while (overlap > 0 && ch != currentText.at(overlap))
				overlap = prefixTable.at(overlap - 1);
			if (ch == currentText.at(overlap))
				++overlap;
			if (overlap == currentText.size())
				overlap = prefixTable.at(overlap - 1);
		}
		if (overlap <= 0 || overlap >= currentText.size())
			return {};
		return trimLeadingAnnouncementBreaks(currentText.mid(overlap));
	}

	void appendDeduplicatedHistoryEntry(QVector<QString> &history, const QString &entry,
	                                    const int historyLimit)
	{
		const auto newEnd = std::ranges::remove(history, entry).begin();
		history.erase(newEnd, history.end());
		history.append(entry);
		if (historyLimit > 0 && history.size() > historyLimit)
			history.remove(0, history.size() - historyLimit);
	}

	bool styleSpanVectorsEquivalent(const QVector<WorldRuntime::StyleSpan> &lhs,
	                                const QVector<WorldRuntime::StyleSpan> &rhs)
	{
		return lhs == rhs;
	}

	bool hasNonPositiveStyleSpan(const QVector<WorldRuntime::StyleSpan> &spans)
	{
		return std::ranges::any_of(spans,
		                           [](const WorldRuntime::StyleSpan &span) { return span.length <= 0; });
	}

	void removeNonPositiveStyleSpans(QVector<WorldRuntime::StyleSpan> &spans)
	{
		if (spans.isEmpty() || !hasNonPositiveStyleSpan(spans))
			return;
		const auto newEnd = std::ranges::remove_if(spans, [](const WorldRuntime::StyleSpan &span)
		                                           { return span.length <= 0; })
		                        .begin();
		spans.erase(newEnd, spans.end());
	}

	void appendPositiveStyleSpans(QVector<WorldRuntime::StyleSpan> &target,
	                              QVector<WorldRuntime::StyleSpan> &source)
	{
		if (hasNonPositiveStyleSpan(source))
			removeNonPositiveStyleSpans(source);
		if (source.isEmpty())
			return;
		if (target.isEmpty())
		{
			target = std::move(source);
			return;
		}
		const qsizetype requiredCapacity = target.size() + source.size();
		if (target.capacity() < requiredCapacity)
		{
			const qsizetype growthCapacity = target.capacity() + qMax(source.size(), target.capacity() / 2);
			target.reserve(qMax(requiredCapacity, growthCapacity));
		}
		for (WorldRuntime::StyleSpan &span : source)
			target.push_back(std::move(span));
	}

	bool lineEntriesEquivalentForCache(const WorldRuntime::LineEntry &lhs, const WorldRuntime::LineEntry &rhs)
	{
		if (lhs.lineNumber != rhs.lineNumber || lhs.flags != rhs.flags || lhs.hardReturn != rhs.hardReturn ||
		    lhs.incomingPresentationPending != rhs.incomingPresentationPending || lhs.time != rhs.time ||
		    lhs.ticks != rhs.ticks || lhs.elapsed != rhs.elapsed || lhs.spans.size() != rhs.spans.size())
		{
			return false;
		}
		if (lhs.text != rhs.text)
		{
			return false;
		}
		return lhs.spans == rhs.spans;
	}

	template <typename Lines> bool runtimeLineNumbersAreContiguous(const Lines &lines)
	{
		if (lines.isEmpty())
			return true;

		qint64 expected = lines.first().lineNumber;
		for (const WorldRuntime::LineEntry &entry : lines)
		{
			if (entry.lineNumber != expected)
				return false;
			++expected;
		}
		return true;
	}

	template <typename Lines>
	int findRuntimeLineIndexByNumberNear(const Lines &runtimeLines, const qint64 lineNumber,
	                                     const int preferredIndex, const bool searchBackwardFirst)
	{
		if (runtimeLines.isEmpty())
			return -1;

		const int boundedPreferredIndex = qBound(0, preferredIndex, sizeToInt(runtimeLines.size()) - 1);
		if (runtimeLines.at(boundedPreferredIndex).lineNumber == lineNumber)
			return boundedPreferredIndex;

		const qint64 firstLineNumber = runtimeLines.first().lineNumber;
		const qint64 denseCandidate  = lineNumber - firstLineNumber;
		if (denseCandidate >= 0 && denseCandidate < runtimeLines.size())
		{
			const int candidateIndex = static_cast<int>(denseCandidate);
			if (runtimeLines.at(candidateIndex).lineNumber == lineNumber)
				return candidateIndex;
		}

		if (runtimeLines.constFirst().lineNumber == lineNumber)
			return 0;
		if (runtimeLines.constLast().lineNumber == lineNumber)
			return sizeToInt(runtimeLines.size()) - 1;

		if (searchBackwardFirst)
		{
			for (int i = boundedPreferredIndex - 1; i >= 0; --i)
			{
				if (runtimeLines.at(i).lineNumber == lineNumber)
					return i;
			}
			for (int i = boundedPreferredIndex + 1; i < runtimeLines.size(); ++i)
			{
				if (runtimeLines.at(i).lineNumber == lineNumber)
					return i;
			}
			return -1;
		}

		for (int i = boundedPreferredIndex + 1; i < runtimeLines.size(); ++i)
		{
			if (runtimeLines.at(i).lineNumber == lineNumber)
				return i;
		}
		for (int i = boundedPreferredIndex - 1; i >= 0; --i)
		{
			if (runtimeLines.at(i).lineNumber == lineNumber)
				return i;
		}
		return -1;
	}

	quint64 hashCombine(const quint64 seed, const quint64 value)
	{
		return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
	}

	quint64 hashStringContent(const QString &text)
	{
		quint64      seed = 1469598103934665603ULL;
		const QChar *data = text.constData();
		for (qsizetype i = 0; i < text.size(); ++i)
		{
			seed ^= static_cast<quint64>(data[i].unicode());
			seed *= 1099511628211ULL;
		}
		return hashCombine(seed, static_cast<quint64>(text.size()));
	}

	quint64 nativeLayoutContentSalt(const quint64 styleKey, const int lineSpacingSetting,
	                                const QFont &layoutFont)
	{
		quint64 salt = styleKey;
		salt         = hashCombine(salt, hashStringContent(layoutFont.toString()));
		salt         = hashCombine(salt, static_cast<quint64>(lineSpacingSetting));
		return salt;
	}

	quint64 nativeLayoutLineCacheHash(const quint64 visualHash, const int effectiveWrapWidth,
	                                  const quint64 layoutContentSalt)
	{
		return hashCombine(hashCombine(visualHash, static_cast<quint64>(effectiveWrapWidth)),
		                   layoutContentSalt);
	}

	bool isActionLinkType(const int actionType)
	{
		return actionType == WorldRuntime::ActionHyperlink || actionType == WorldRuntime::ActionSend ||
		       actionType == WorldRuntime::ActionPrompt;
	}

	void ensureCursorVisibleNowAndQueued(QPlainTextEdit *edit)
	{
		if (!edit)
			return;

		edit->ensureCursorVisible();
		if (!edit->viewport()->rect().intersects(edit->cursorRect()))
			edit->centerCursor();
		edit->viewport()->update();
		QPointer<QPlainTextEdit> guard(edit);
		QMetaObject::invokeMethod(
		    edit,
		    [guard]
		    {
			    if (!guard)
				    return;
			    guard->ensureCursorVisible();
			    if (!guard->viewport()->rect().intersects(guard->cursorRect()))
				    guard->centerCursor();
			    guard->viewport()->update();
		    },
		    Qt::QueuedConnection);
	}

	int inputVerticalChromePx(const QPlainTextEdit *edit, const QMargins &viewportMargins, const int frame)
	{
		if (!edit)
			return frame * 2;
		const QMargins contentsMargins = edit->contentsMargins();
		int            documentMargins = 0;
		if (const QTextDocument *doc = edit->document())
			documentMargins = qMax(0, qCeil(doc->documentMargin())) * 2;
		return frame * 2 + contentsMargins.top() + contentsMargins.bottom() + viewportMargins.top() +
		       viewportMargins.bottom() + documentMargins;
	}

	QString htmlStyleForSpan(const WorldRuntime::StyleSpan &span, const QColor &defaultTextColour,
	                         bool useCustomLinkColour, const QColor &hyperlinkColour, bool showBold,
	                         bool showItalic, bool showUnderline, bool alternativeInverse,
	                         bool underlineHyperlinks)
	{
		QColor foreground = span.fore;
		QColor background = span.back;
		if (span.inverse)
		{
			qSwap(foreground, background);
			if (alternativeInverse && span.bold)
				qSwap(foreground, background);
		}

		const bool hasLinkAction = isActionLinkType(span.actionType) && !span.action.isEmpty() &&
		                           !hasUnresolvedMxpTextEntityReference(span.action);
		if (!foreground.isValid())
		{
			if (hasLinkAction && useCustomLinkColour && hyperlinkColour.isValid())
				foreground = hyperlinkColour;
			else
				foreground = defaultTextColour;
		}

		QStringList styles;
		if (foreground.isValid())
			styles.push_back(QStringLiteral("color:%1").arg(foreground.name()));
		if (background.isValid())
			styles.push_back(QStringLiteral("background-color:%1").arg(background.name()));
		if (span.bold && showBold)
			styles.push_back(QStringLiteral("font-weight:bold"));
		if (span.italic && showItalic)
			styles.push_back(QStringLiteral("font-style:italic"));
		if (span.strike)
			styles.push_back(QStringLiteral("text-decoration-line:line-through"));
		const bool spanUnderline = span.underline && showUnderline;
		const bool linkUnderline = hasLinkAction && underlineHyperlinks;
		if (spanUnderline || linkUnderline)
			styles.push_back(QStringLiteral("text-decoration:underline"));

		return styles.join(QLatin1Char(';'));
	}

	[[nodiscard]] bool hasConfiguredTextRectangle(const WorldRuntime::TextRectangleSettings &settings)
	{
		return settings.left != 0 || settings.top != 0 || settings.right != 0 || settings.bottom != 0;
	}

	[[nodiscard]] int saturatedIntAdd(const int value, const int increment)
	{
		const qint64 result = static_cast<qint64>(value) + static_cast<qint64>(increment);
		return static_cast<int>(qBound(static_cast<qint64>(std::numeric_limits<int>::min()), result,
		                               static_cast<qint64>(std::numeric_limits<int>::max())));
	}

	[[nodiscard]] QRect expandedTextRectangleFrame(const QRect &textRect, const int borderOffset,
	                                               const QRect &clipRect)
	{
		if (textRect.isEmpty() || clipRect.isEmpty())
			return {};

		const qint64 extent = qMax(0, borderOffset);
		const qint64 left =
		    qMax(static_cast<qint64>(clipRect.left()), static_cast<qint64>(textRect.left()) - extent);
		const qint64 top =
		    qMax(static_cast<qint64>(clipRect.top()), static_cast<qint64>(textRect.top()) - extent);
		const qint64 right =
		    qMin(static_cast<qint64>(clipRect.right()), static_cast<qint64>(textRect.right()) + extent);
		const qint64 bottom =
		    qMin(static_cast<qint64>(clipRect.bottom()), static_cast<qint64>(textRect.bottom()) + extent);
		if (left > right || top > bottom)
			return {};
		return {QPoint(static_cast<int>(left), static_cast<int>(top)),
		        QPoint(static_cast<int>(right), static_cast<int>(bottom))};
	}

	[[nodiscard]] int effectiveTextRectangleBorderWidth(const QRect &frameRect, const int requestedWidth)
	{
		if (frameRect.isEmpty() || requestedWidth <= 0)
			return 0;
		const int minimumDimension = qMin(frameRect.width(), frameRect.height());
		const int maximumLayers    = minimumDimension / 2 + minimumDimension % 2;
		return qMin(requestedWidth, maximumLayers);
	}

	[[nodiscard]] QRect normalizeTextRectangleForClient(const WorldRuntime::TextRectangleSettings &settings,
	                                                    const QSize                               &clientSize)
	{
		const int clientWidth  = qMax(0, clientSize.width());
		const int clientHeight = qMax(0, clientSize.height());
		if (clientWidth <= 0 || clientHeight <= 0)
			return {};

		if (!hasConfiguredTextRectangle(settings))
			return {0, 0, clientWidth, clientHeight};

		int left   = settings.left;
		int top    = settings.top;
		int right  = settings.right;
		int bottom = settings.bottom;

		if (right <= 0)
		{
			right = saturatedIntAdd(right, clientWidth);
			right = qMax(right, saturatedIntAdd(left, 20));
		}

		if (bottom <= 0)
		{
			bottom = saturatedIntAdd(bottom, clientHeight);
			bottom = qMax(bottom, saturatedIntAdd(top, 20));
		}

		left   = qBound(0, left, clientWidth);
		top    = qBound(0, top, clientHeight);
		right  = qBound(left, right, clientWidth);
		bottom = qBound(top, bottom, clientHeight);
		return {left, top, right - left, bottom - top};
	}

	[[nodiscard]] QRect outputTextRectangleForClient(const QSize &clientSize, const WorldRuntime *runtime)
	{
		if (clientSize.width() <= 0 || clientSize.height() <= 0)
			return {};
		if (!runtime)
			return {
			    {0, 0},
                clientSize
            };
		return normalizeTextRectangleForClient(runtime->textRectangle(), clientSize);
	}

	[[nodiscard]] QImage transparentColorKeyedCopy(const QImage &source, const QRgb keyRgb)
	{
		if (source.isNull())
			return source;
		QImage image = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		image.setDevicePixelRatio(source.devicePixelRatio());
		for (int y = 0; y < image.height(); ++y)
		{
			auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
			for (int x = 0; x < image.width(); ++x)
			{
				if ((line[x] & 0x00FFFFFF) == (keyRgb & 0x00FFFFFF))
					line[x] = 0;
			}
		}
		return image;
	}

	[[nodiscard]] QSize imageLogicalSize(const QImage &image)
	{
		if (image.isNull())
			return {};
		const QSizeF logicalSize = image.deviceIndependentSize();
		return {qMax(1, static_cast<int>(std::ceil(logicalSize.width()))),
		        qMax(1, static_cast<int>(std::ceil(logicalSize.height())))};
	}

	[[nodiscard]] bool traceOutputBackfillEnabled()
	{
		static const bool enabled = []
		{
			const QByteArray value = qgetenv("QMUD_TRACE_BACKFILL");
			if (value.isEmpty())
				return false;
			return value != "0" && value.compare("false", Qt::CaseInsensitive) != 0 &&
			       value.compare("n", Qt::CaseInsensitive) != 0;
		}();
		return enabled;
	}

	[[nodiscard]] bool nativeCanvasDiagnosticsEnabled()
	{
		static const bool enabled = []
		{
			const QByteArray value = qgetenv("QMUD_NATIVE_CANVAS_DIAGNOSTICS");
			if (!value.isEmpty())
			{
				return value != "0" && value.compare("false", Qt::CaseInsensitive) != 0 &&
				       value.compare("n", Qt::CaseInsensitive) != 0;
			}
			const QString appName = QCoreApplication::applicationName().trimmed();
			return appName.startsWith(QStringLiteral("tst_"), Qt::CaseInsensitive);
		}();
		return enabled;
	}

	[[nodiscard]] QString traceWorldName(const WorldRuntime *runtime)
	{
		if (!runtime)
			return QStringLiteral("<null>");
		QString name = runtime->worldAttributes().value(QStringLiteral("name")).trimmed();
		if (!name.isEmpty())
			return name;
		return QStringLiteral("<unnamed>");
	}

	const QSet<QString> &worldViewRuntimeSettingsAttributeKeys()
	{
		static const QSet<QString> keys = {QStringLiteral("output_font_name"),
		                                   QStringLiteral("input_font_name"),
		                                   QStringLiteral("output_font_height"),
		                                   QStringLiteral("input_font_height"),
		                                   QStringLiteral("output_font_weight"),
		                                   QStringLiteral("input_font_weight"),
		                                   QStringLiteral("input_font_italic"),
		                                   QStringLiteral("output_font_charset"),
		                                   QStringLiteral("input_font_charset"),
		                                   QStringLiteral("use_default_output_font"),
		                                   QStringLiteral("use_default_input_font"),
		                                   QStringLiteral("input_background_colour"),
		                                   QStringLiteral("input_text_colour"),
		                                   QStringLiteral("output_background_colour"),
		                                   QStringLiteral("output_text_colour"),
		                                   QStringLiteral("timestamp_output"),
		                                   QStringLiteral("timestamp_output_text_colour"),
		                                   QStringLiteral("timestamp_output_back_colour"),
		                                   QStringLiteral("timestamp_input"),
		                                   QStringLiteral("timestamp_input_text_colour"),
		                                   QStringLiteral("timestamp_input_back_colour"),
		                                   QStringLiteral("timestamp_notes"),
		                                   QStringLiteral("timestamp_notes_text_colour"),
		                                   QStringLiteral("timestamp_notes_back_colour"),
		                                   QStringLiteral("wrap_column"),
		                                   QStringLiteral("max_output_lines"),
		                                   QStringLiteral("wrap"),
		                                   QStringLiteral("auto_wrap_window_width"),
		                                   QStringLiteral("naws"),
		                                   QStringLiteral("wrap_input"),
		                                   QStringLiteral("show_bold"),
		                                   QStringLiteral("show_italic"),
		                                   QStringLiteral("show_underline"),
		                                   QStringLiteral("alternative_inverse"),
		                                   QStringLiteral("line_spacing"),
		                                   QStringLiteral("fade_output_buffer_after_seconds"),
		                                   QStringLiteral("fade_output_opacity_percent"),
		                                   QStringLiteral("fade_output_seconds"),
		                                   QStringLiteral("pixel_offset"),
		                                   QStringLiteral("display_my_input"),
		                                   QStringLiteral("line_information"),
		                                   QStringLiteral("escape_deletes_input"),
		                                   QStringLiteral("save_deleted_command"),
		                                   QStringLiteral("partial_save_character_threshold"),
		                                   QStringLiteral("confirm_on_paste"),
		                                   QStringLiteral("ctrl_backspace_deletes_last_word"),
		                                   QStringLiteral("arrows_change_history"),
		                                   QStringLiteral("arrow_keys_wrap"),
		                                   QStringLiteral("arrow_recalls_partial"),
		                                   QStringLiteral("alt_arrow_recalls_partial"),
		                                   QStringLiteral("ctrl_z_goes_to_end_of_buffer"),
		                                   QStringLiteral("ctrl_p_goes_to_previous_command"),
		                                   QStringLiteral("ctrl_n_goes_to_next_command"),
		                                   QStringLiteral("confirm_before_replacing_typing"),
		                                   QStringLiteral("double_click_inserts"),
		                                   QStringLiteral("double_click_sends"),
		                                   QStringLiteral("auto_repeat"),
		                                   QStringLiteral("lower_case_tab_completion"),
		                                   QStringLiteral("tab_completion_excludes_symbol_prefix"),
		                                   QStringLiteral("tab_completion_excludes_symbol_suffix"),
		                                   QStringLiteral("tab_completion_space"),
		                                   QStringLiteral("tab_completion_lines"),
		                                   QStringLiteral("auto_resize_command_window"),
		                                   QStringLiteral("auto_resize_minimum_lines"),
		                                   QStringLiteral("auto_resize_maximum_lines"),
		                                   QStringLiteral("keep_commands_on_same_line"),
		                                   QStringLiteral("no_echo_off"),
		                                   QStringLiteral("echo_force_terminates_partial_prompts"),
		                                   QStringLiteral("always_record_command_history"),
		                                   QStringLiteral("hyperlink_adds_to_command_history"),
		                                   QStringLiteral("use_custom_link_colour"),
		                                   QStringLiteral("underline_hyperlinks"),
		                                   QStringLiteral("hyperlink_colour"),
		                                   QStringLiteral("history_lines"),
		                                   QStringLiteral("auto_pause"),
		                                   QStringLiteral("keep_pause_at_bottom"),
		                                   QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName),
		                                   QStringLiteral("start_paused")};
		return keys;
	}

	const QSet<QString> &worldViewRuntimeSettingsMultilineAttributeKeys()
	{
		static const QSet<QString> keys = {QStringLiteral("tab_completion_defaults")};
		return keys;
	}

	const QSet<QString> &worldViewRuntimeSettingsRebuildAttributeKeys()
	{
		// Keep this set aligned with output-rendering branches in applyRuntimeSettingsImpl().
		// Keys listed here require rebuilding existing buffered output to avoid stale formatting/layout.
		static const QSet<QString> keys = {QStringLiteral("output_font_name"),
		                                   QStringLiteral("output_font_height"),
		                                   QStringLiteral("output_font_weight"),
		                                   QStringLiteral("output_font_charset"),
		                                   QStringLiteral("use_default_output_font"),
		                                   QStringLiteral("output_background_colour"),
		                                   QStringLiteral("output_text_colour"),
		                                   QStringLiteral("timestamp_output"),
		                                   QStringLiteral("timestamp_output_text_colour"),
		                                   QStringLiteral("timestamp_output_back_colour"),
		                                   QStringLiteral("timestamp_input"),
		                                   QStringLiteral("timestamp_input_text_colour"),
		                                   QStringLiteral("timestamp_input_back_colour"),
		                                   QStringLiteral("timestamp_notes"),
		                                   QStringLiteral("timestamp_notes_text_colour"),
		                                   QStringLiteral("timestamp_notes_back_colour"),
		                                   QStringLiteral("show_bold"),
		                                   QStringLiteral("show_italic"),
		                                   QStringLiteral("show_underline"),
		                                   QStringLiteral("alternative_inverse"),
		                                   QStringLiteral("line_spacing")};
		return keys;
	}

	const QSet<QString> &worldViewRuntimeSettingsRebuildMultilineAttributeKeys()
	{
		static const QSet<QString> keys = {};
		return keys;
	}

	const QSet<QString> &worldViewEnabledBooleanAttributeKeys()
	{
		static const QSet<QString> keys = {QStringLiteral("wrap"),
		                                   QStringLiteral("auto_wrap_window_width"),
		                                   QStringLiteral("naws"),
		                                   QStringLiteral("wrap_input"),
		                                   QStringLiteral("alternative_inverse"),
		                                   QStringLiteral("display_my_input"),
		                                   QStringLiteral("line_information"),
		                                   QStringLiteral("escape_deletes_input"),
		                                   QStringLiteral("save_deleted_command"),
		                                   QStringLiteral("confirm_on_paste"),
		                                   QStringLiteral("ctrl_backspace_deletes_last_word"),
		                                   QStringLiteral("arrows_change_history"),
		                                   QStringLiteral("arrow_keys_wrap"),
		                                   QStringLiteral("arrow_recalls_partial"),
		                                   QStringLiteral("alt_arrow_recalls_partial"),
		                                   QStringLiteral("ctrl_z_goes_to_end_of_buffer"),
		                                   QStringLiteral("ctrl_p_goes_to_previous_command"),
		                                   QStringLiteral("ctrl_n_goes_to_next_command"),
		                                   QStringLiteral("confirm_before_replacing_typing"),
		                                   QStringLiteral("double_click_inserts"),
		                                   QStringLiteral("double_click_sends"),
		                                   QStringLiteral("auto_repeat"),
		                                   QStringLiteral("lower_case_tab_completion"),
		                                   QStringLiteral("tab_completion_excludes_symbol_prefix"),
		                                   QStringLiteral("tab_completion_excludes_symbol_suffix"),
		                                   QStringLiteral("tab_completion_space"),
		                                   QStringLiteral("auto_resize_command_window"),
		                                   QStringLiteral("keep_commands_on_same_line"),
		                                   QStringLiteral("no_echo_off"),
		                                   QStringLiteral("echo_force_terminates_partial_prompts"),
		                                   QStringLiteral("always_record_command_history"),
		                                   QStringLiteral("hyperlink_adds_to_command_history"),
		                                   QStringLiteral("use_custom_link_colour"),
		                                   QStringLiteral("underline_hyperlinks"),
		                                   QStringLiteral("auto_pause"),
		                                   QStringLiteral("keep_pause_at_bottom"),
		                                   QStringLiteral("start_paused"),
		                                   QStringLiteral("use_default_output_font"),
		                                   QStringLiteral("use_default_input_font")};
		return keys;
	}

	const QSet<QString> &worldViewDisabledBooleanAttributeKeys()
	{
		static const QSet<QString> keys = {QStringLiteral("show_bold"), QStringLiteral("show_italic"),
		                                   QStringLiteral("show_underline")};
		return keys;
	}

	const QSet<QString> &worldViewNumericAttributeKeys()
	{
		static const QSet<QString> keys = {QStringLiteral("output_font_height"),
		                                   QStringLiteral("input_font_height"),
		                                   QStringLiteral("output_font_weight"),
		                                   QStringLiteral("input_font_weight"),
		                                   QStringLiteral("input_font_italic"),
		                                   QStringLiteral("output_font_charset"),
		                                   QStringLiteral("input_font_charset"),
		                                   QStringLiteral("wrap_column"),
		                                   QStringLiteral("max_output_lines"),
		                                   QStringLiteral("line_spacing"),
		                                   QStringLiteral("fade_output_buffer_after_seconds"),
		                                   QStringLiteral("fade_output_opacity_percent"),
		                                   QStringLiteral("fade_output_seconds"),
		                                   QStringLiteral("pixel_offset"),
		                                   QStringLiteral("partial_save_character_threshold"),
		                                   QStringLiteral("tab_completion_lines"),
		                                   QStringLiteral("auto_resize_minimum_lines"),
		                                   QStringLiteral("auto_resize_maximum_lines"),
		                                   QStringLiteral("history_lines"),
		                                   QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName)};
		return keys;
	}

	const QSet<QString> &worldViewColorAttributeKeys()
	{
		static const QSet<QString> keys = {QStringLiteral("input_background_colour"),
		                                   QStringLiteral("input_text_colour"),
		                                   QStringLiteral("output_background_colour"),
		                                   QStringLiteral("output_text_colour"),
		                                   QStringLiteral("timestamp_output_text_colour"),
		                                   QStringLiteral("timestamp_output_back_colour"),
		                                   QStringLiteral("timestamp_input_text_colour"),
		                                   QStringLiteral("timestamp_input_back_colour"),
		                                   QStringLiteral("timestamp_notes_text_colour"),
		                                   QStringLiteral("timestamp_notes_back_colour"),
		                                   QStringLiteral("hyperlink_colour")};
		return keys;
	}

	bool isEnabledFlagValue(const QString &value)
	{
		return value.compare(QStringLiteral("y"), Qt::CaseInsensitive) == 0 ||
		       value.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0 ||
		       value == QStringLiteral("1");
	}

	bool isDisabledFlagValue(const QString &value)
	{
		return value.compare(QStringLiteral("n"), Qt::CaseInsensitive) == 0 ||
		       value.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0 ||
		       value == QStringLiteral("0");
	}

	int canonicalWorldViewNumericValue(const QString &key, const QString &value)
	{
		bool ok     = false;
		int  parsed = value.toInt(&ok);
		if (key == QStringLiteral("line_spacing"))
			return ok && parsed >= 0 ? parsed : 0;
		if (key == QStringLiteral("fade_output_buffer_after_seconds"))
			return ok && parsed >= 0 ? parsed : 0;
		if (key == QStringLiteral("fade_output_opacity_percent"))
		{
			if (!ok)
				parsed = 100;
			return qBound(0, parsed, 100);
		}
		if (key == QStringLiteral("fade_output_seconds"))
			return ok && parsed > 0 ? parsed : 1;
		if (key == QStringLiteral("partial_save_character_threshold"))
			return ok ? qBound(0, parsed, 200) : 10;
		if (key == QStringLiteral("tab_completion_lines"))
			return ok && parsed >= 1 ? parsed : 200;
		if (key == QStringLiteral("auto_resize_minimum_lines"))
			return ok && parsed > 0 ? parsed : 1;
		if (key == QStringLiteral("auto_resize_maximum_lines"))
			return ok && parsed > 0 ? parsed : 20;
		if (key == QStringLiteral("history_lines"))
			return ok && parsed >= 0 ? parsed : 0;
		return ok ? parsed : 0;
	}

	QString decodeMxpMenuText(QString text)
	{
		if (text.isEmpty())
			return {};

		text = QUrl::fromPercentEncoding(text.toUtf8());
		if (!text.contains(QLatin1Char('&')))
			return text;

		QString result;
		result.reserve(text.size());
		for (qsizetype i = 0; i < text.size(); ++i)
		{
			const QChar ch = text.at(i);
			if (ch != QLatin1Char('&'))
			{
				result.append(ch);
				continue;
			}

			const qsizetype semi = text.indexOf(QLatin1Char(';'), i + 1);
			if (semi < 0)
			{
				result.append(ch);
				continue;
			}

			const QString entity = text.mid(i + 1, semi - i - 1).trimmed();
			QString       decoded;
			if (entity.compare(QStringLiteral("quot"), Qt::CaseInsensitive) == 0)
				decoded = QStringLiteral("\"");
			else if (entity.compare(QStringLiteral("apos"), Qt::CaseInsensitive) == 0)
				decoded = QStringLiteral("'");
			else if (entity.compare(QStringLiteral("amp"), Qt::CaseInsensitive) == 0)
				decoded = QStringLiteral("&");
			else if (entity.compare(QStringLiteral("lt"), Qt::CaseInsensitive) == 0)
				decoded = QStringLiteral("<");
			else if (entity.compare(QStringLiteral("gt"), Qt::CaseInsensitive) == 0)
				decoded = QStringLiteral(">");
			else if (entity.startsWith(QLatin1Char('#')))
			{
				bool     ok = false;
				uint32_t code;
				if (entity.size() > 2 &&
				    (entity.at(1) == QLatin1Char('x') || entity.at(1) == QLatin1Char('X')))
					code = entity.mid(2).toUInt(&ok, 16);
				else
					code = entity.mid(1).toUInt(&ok, 10);
				if (ok && code <= 0x10FFFFu)
					decoded = QString(QChar::fromUcs4(code));
			}

			if (decoded.isEmpty())
			{
				result.append(ch);
				continue;
			}

			result.append(decoded);
			i = semi;
		}
		return result;
	}

	class ContextMenuDismissReplayFilter final : public QObject
	{
		public:
			explicit ContextMenuDismissReplayFilter(const QMenu *menu) : m_menu(menu)
			{
			}

			[[nodiscard]] bool hasReplayPoint() const
			{
				return m_hasReplayPoint;
			}

			[[nodiscard]] QPoint replayPoint() const
			{
				return m_replayPoint;
			}

			bool eventFilter(QObject *watched, QEvent *event) override
			{
				if (const auto *watchedWidget = qobject_cast<QWidget *>(watched);
				    m_menu && watchedWidget &&
				    (watchedWidget == m_menu || m_menu->isAncestorOf(watchedWidget)))
					return false;

				if (event->type() == QEvent::MouseButtonPress)
				{
					if (const auto *mouse = dynamic_cast<QMouseEvent *>(event);
					    mouse && mouse->button() == Qt::RightButton)
					{
						m_hasReplayPoint = true;
						m_replayPoint    = mouse->globalPosition().toPoint();
					}
				}
				else if (event->type() == QEvent::ContextMenu)
				{
					if (const auto *contextEvent = dynamic_cast<QContextMenuEvent *>(event);
					    contextEvent && contextEvent->reason() == QContextMenuEvent::Mouse)
					{
						m_hasReplayPoint = true;
						m_replayPoint    = contextEvent->globalPos();
					}
				}
				return false;
			}

		private:
			const QMenu *m_menu{nullptr};
			bool         m_hasReplayPoint{false};
			QPoint       m_replayPoint;
	};

	void          forceOpaqueMenu(QMenu *menu);

	constexpr int kMiniMouseShift      = 0x01;
	constexpr int kMiniMouseCtrl       = 0x02;
	constexpr int kMiniMouseAlt        = 0x04;
	constexpr int kMiniMouseLeft       = 0x10;
	constexpr int kMiniMouseRight      = 0x20;
	constexpr int kMiniMouseDouble     = 0x40;
	constexpr int kMiniMouseNotFirst   = 0x80;
	constexpr int kMiniMouseScrollBack = 0x100;
	constexpr int kMiniMouseMiddle     = 0x200;
	const auto    kLineInfoTooltipId   = QStringLiteral("__line_info__");

	bool          miniWindowMouseDebugEnabled()
	{
		static const bool enabled =
		    !qmudEnvironmentVariableIsEmpty(QStringLiteral("QMUD_DEBUG_MINIWINDOW_MOUSE"));
		return enabled;
	}

	void miniWindowMouseDebug(const QString &message)
	{
		if (!miniWindowMouseDebugEnabled())
			return;
		fprintf(stderr, "MINIWIN_MOUSE %s\n", message.toUtf8().constData());
	}

	int withMiniWindowModifierFlags(int flags)
	{
		const Qt::KeyboardModifiers modifiers = QGuiApplication::keyboardModifiers();
		if (modifiers & Qt::ShiftModifier)
			flags |= kMiniMouseShift;
		if (modifiers & Qt::ControlModifier)
			flags |= kMiniMouseCtrl;
		if (modifiers & Qt::AltModifier)
			flags |= kMiniMouseAlt;
		return flags;
	}

	QCursor hotspotCursor(int code)
	{
		switch (code)
		{
		case -1:
			return Qt::BlankCursor;
		case 0:
			return Qt::ArrowCursor;
		case 1:
			return Qt::PointingHandCursor;
		case 2:
			return Qt::IBeamCursor;
		case 3:
			return Qt::CrossCursor;
		case 4:
			return Qt::WaitCursor;
		case 5:
			return Qt::UpArrowCursor;
		case 6:
			return Qt::SizeFDiagCursor;
		case 7:
			return Qt::SizeBDiagCursor;
		case 8:
			return Qt::SizeHorCursor;
		case 9:
			return Qt::SizeVerCursor;
		case 10:
			return Qt::SizeAllCursor;
		case 11:
			return Qt::ForbiddenCursor;
		case 12:
			return Qt::WhatsThisCursor;
		default:
			return Qt::ArrowCursor;
		}
	}

	QString formatHotspotTooltip(const QString &tooltip)
	{
		const qsizetype split = tooltip.indexOf(QLatin1Char('\t'));
		if (split < 0)
			return tooltip;

		const QString title  = tooltip.left(split);
		const QString body   = tooltip.mid(split + 1);
		auto          toHtml = [](const QString &text)
		{ return text.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")); };

		if (title.isEmpty())
			return toHtml(body);
		if (body.isEmpty())
			return QStringLiteral("<b>%1</b>").arg(toHtml(title));
		return QStringLiteral("<b>%1</b><br>%2").arg(toHtml(title), toHtml(body));
	}

	bool hasScaledAbsoluteRect(const MiniWindow *window)
	{
		if (!window)
			return false;
		if ((window->flags & kMiniWindowAbsoluteLocation) == 0)
			return false;
		return window->rect.width() != window->width || window->rect.height() != window->height;
	}

	QRegion expandedMiniWindowDirtyRegion(const QRegion &region, const QRect &clipRect)
	{
		QRegion expanded;
		for (const QRect &rect : region)
			expanded += rect.adjusted(-1, -1, 1, 1).intersected(clipRect);
		return expanded;
	}

	QPoint miniWindowDisplayToContent(const MiniWindow *window, const QPoint &displayPoint)
	{
		if (!hasScaledAbsoluteRect(window))
			return displayPoint;

		const int displayWidth  = qMax(1, window->rect.width());
		const int displayHeight = qMax(1, window->rect.height());
		const int contentWidth  = qMax(1, window->width);
		const int contentHeight = qMax(1, window->height);

		const int x = qBound(0, (displayPoint.x() * contentWidth) / displayWidth, contentWidth - 1);
		const int y = qBound(0, (displayPoint.y() * contentHeight) / displayHeight, contentHeight - 1);
		return {x, y};
	}

	QPoint miniWindowDisplayToContentUnbounded(const MiniWindow *window, const QPoint &displayPoint)
	{
		if (!hasScaledAbsoluteRect(window))
			return displayPoint;

		const int displayWidth  = qMax(1, window->rect.width());
		const int displayHeight = qMax(1, window->rect.height());
		const int contentWidth  = qMax(1, window->width);
		const int contentHeight = qMax(1, window->height);

		const int x = (displayPoint.x() * contentWidth) / displayWidth;
		const int y = (displayPoint.y() * contentHeight) / displayHeight;
		return {x, y};
	}

	QPoint miniWindowContentToDisplay(const MiniWindow *window, const QPoint &contentPoint)
	{
		if (!hasScaledAbsoluteRect(window))
			return contentPoint;

		const int displayWidth  = qMax(0, window->rect.width());
		const int displayHeight = qMax(0, window->rect.height());
		const int contentWidth  = qMax(1, window->width);
		const int contentHeight = qMax(1, window->height);

		const int x = qBound(0,
		                     qRound(static_cast<double>(contentPoint.x()) *
		                            static_cast<double>(displayWidth) / static_cast<double>(contentWidth)),
		                     displayWidth);
		const int y = qBound(0,
		                     qRound(static_cast<double>(contentPoint.y()) *
		                            static_cast<double>(displayHeight) / static_cast<double>(contentHeight)),
		                     displayHeight);
		return {x, y};
	}

	QRect positionImageRect(const QSize &imageSize, const QSize &clientSize, const QSize &ownerSize,
	                        int position)
	{
		const int w            = imageSize.width();
		const int h            = imageSize.height();
		const int clientWidth  = clientSize.width();
		const int clientHeight = clientSize.height();
		const int ownerWidth   = ownerSize.width();
		const int ownerHeight  = ownerSize.height();

		switch (position)
		{
		case 0:
			return {0, 0, clientWidth, clientHeight};
		case 1:
			if (h > 0)
			{
				const double ratio = static_cast<double>(w) / static_cast<double>(h);
				return {0, 0, static_cast<int>(clientHeight * ratio), clientHeight};
			}
			return {0, 0, clientWidth, clientHeight};
		case 2:
			return {0, 0, ownerWidth, ownerHeight};
		case 3:
			if (h > 0)
			{
				const double ratio = static_cast<double>(w) / static_cast<double>(h);
				return {0, 0, static_cast<int>(ownerHeight * ratio), ownerHeight};
			}
			return {0, 0, ownerWidth, ownerHeight};
		case 4:
			return {0, 0, w, h};
		case 5:
			return {(clientWidth - w) / 2, 0, w, h};
		case 6:
			return {clientWidth - w, 0, w, h};
		case 7:
			return {clientWidth - w, (clientHeight - h) / 2, w, h};
		case 8:
			return {clientWidth - w, clientHeight - h, w, h};
		case 9:
			return {(clientWidth - w) / 2, clientHeight - h, w, h};
		case 10:
			return {0, clientHeight - h, w, h};
		case 11:
			return {0, (clientHeight - h) / 2, w, h};
		case 12:
			return {(clientWidth - w) / 2, (clientHeight - h) / 2, w, h};
		default:
			break;
		}
		return {0, 0, w, h};
	}

	constexpr ushort kNativeLineSeparatorCode = 0x2028;

	int              nativeEstimatedHardBreakRows(const QString &text)
	{
		int          rows = 1;
		const QChar *data = text.constData();
		for (qsizetype index = 0; index < text.size(); ++index)
		{
			const ushort code = data[index].unicode();
			if (code == '\n' || code == kNativeLineSeparatorCode)
				++rows;
		}
		return qMax(1, rows);
	}

	bool nativeTextFitsEstimatedSingleRow(const QString &text, const int columnsPerRow)
	{
		if (text.size() > columnsPerRow)
			return false;

		const QChar *data = text.constData();
		for (qsizetype index = 0; index < text.size(); ++index)
		{
			const ushort code = data[index].unicode();
			if (code == '\n' || code == kNativeLineSeparatorCode)
				return false;
		}
		return true;
	}

	bool nativeEstimatedWhitespace(const ushort code)
	{
		switch (code)
		{
		case ' ':
		case '\t':
		case '\r':
		case '\v':
		case '\f':
			return true;
		default:
			break;
		}
		return false;
	}
} // namespace

class WrapTextBrowser : public QAbstractScrollArea
{
	public:
		enum LineWrapMode
		{
			NoWrap,
			WidgetWidth,
		};

		explicit WrapTextBrowser(WorldView *view, QWidget *parent = nullptr, bool isLive = false)
		    : QAbstractScrollArea(parent), m_view(view), m_isLive(isLive)
		{
			setFrameShape(QFrame::NoFrame);
			setViewport(new QWidget(this));
			if (QWidget *const vp = viewport())
			{
				vp->setAutoFillBackground(false);
				vp->setAttribute(Qt::WA_OpaquePaintEvent, false);
			}
			setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		}

		void setLineWrapMode(const LineWrapMode mode)
		{
			m_lineWrapMode = mode;
		}

		[[nodiscard]] LineWrapMode lineWrapMode() const
		{
			return m_lineWrapMode;
		}

		void setViewportMarginsPublic(int left, int top, int right, int bottom)
		{
			setViewportMargins(left, top, right, bottom);
		}

		[[nodiscard]] QMargins viewportMarginsPublic() const
		{
			return viewportMargins();
		}

	protected:
		void paintEvent(QPaintEvent *event) override
		{
			if (property("qmud_native_text_suppressed").toBool())
			{
				if (QWidget *const viewportWidget = viewport())
				{
					QPainter painter(viewportWidget);
					painter.setCompositionMode(QPainter::CompositionMode_Source);
					painter.fillRect(event ? event->rect() : viewportWidget->rect(), Qt::transparent);
				}
				return;
			}
			QAbstractScrollArea::paintEvent(event);
		}

		void mouseMoveEvent(QMouseEvent *event) override
		{
			if (m_view && m_view->handleMiniWindowMouseMove(event, viewport()))
			{
				event->accept();
				return;
			}
			QAbstractScrollArea::mouseMoveEvent(event);
		}

		void mousePressEvent(QMouseEvent *event) override
		{
			if (m_view && m_view->handleMiniWindowMousePress(event, false, viewport()))
			{
				event->accept();
				return;
			}
			QAbstractScrollArea::mousePressEvent(event);
		}

		void mouseReleaseEvent(QMouseEvent *event) override
		{
			if (m_view && m_view->handleMiniWindowMouseRelease(event, viewport()))
			{
				event->accept();
				return;
			}
			QAbstractScrollArea::mouseReleaseEvent(event);
		}

		void mouseDoubleClickEvent(QMouseEvent *event) override
		{
			if (m_view && m_view->handleMiniWindowMousePress(event, true, viewport()))
			{
				event->accept();
				return;
			}
			QAbstractScrollArea::mouseDoubleClickEvent(event);
		}

		void wheelEvent(QWheelEvent *event) override
		{
			if (m_view && m_view->handleMiniWindowWheel(event, viewport()))
			{
				event->accept();
				return;
			}
			if (m_view)
			{
				m_view->handleOutputWheel(event);
				event->accept();
				return;
			}
			QAbstractScrollArea::wheelEvent(event);
		}

		void keyPressEvent(QKeyEvent *event) override
		{
			if (m_view && m_view->handleWorldHotkey(event))
				return;
			if (m_view && m_view->handleCommandOptionShortcut(event))
				return;
			if (m_view && m_view->handleCommandHistoryShortcut(event))
				return;
			if (m_view && m_view->handleOutputReviewShortcut(event))
				return;
			if (m_view && m_view->handleOutputNavigationShortcut(event))
			{
				m_view->noteUserScrollAction();
				return;
			}
			if (m_isLive)
			{
				event->accept();
				return;
			}
			if (isPhysicalOutputNavigationKey(event))
			{
				event->accept();
				return;
			}
			QAbstractScrollArea::keyPressEvent(event);
		}

		void contextMenuEvent(QContextMenuEvent *event) override
		{
			if (m_view)
			{
				const QPoint local = m_view->mapEventToOutputStack(QPointF(event->pos()), viewport());
				if (m_view->m_outputStack && m_view->m_outputStack->rect().contains(local))
				{
					QString hotspotId;
					QString windowName;
					if (m_view->hitTestMiniWindow(local, hotspotId, windowName, true))
						return;
				}
				if (m_view->showWorldContextMenuAtGlobalPos(event->globalPos()))
					return;
			}
			QAbstractScrollArea::contextMenuEvent(event);
		}

	private:
		WorldView   *m_view{nullptr};
		bool         m_isLive{false};
		LineWrapMode m_lineWrapMode{NoWrap};
};

class WorldOutputCanvas : public QWidget
{
	public:
		explicit WorldOutputCanvas(WorldView *view, QWidget *parent = nullptr) : QWidget(parent), m_view(view)
		{
			setAccessibleName(QStringLiteral("World output"));
			setProperty(kWorldOutputAccessibleProperty, true);
			setAttribute(Qt::WA_TransparentForMouseEvents);
			setAttribute(Qt::WA_OpaquePaintEvent);
			setAutoFillBackground(false);
		}

		[[nodiscard]] WorldView *worldView() const
		{
			return m_view;
		}

	protected:
		void paintEvent(QPaintEvent *event) override
		{
			if (!m_view)
				return;
			const QRegion dirtyRegion = event ? event->region() : QRegion(rect());
			QPainter      painter(this);
			m_view->paintNativeOutputCanvas(&painter, dirtyRegion);
		}

	private:
		WorldView *m_view{nullptr};
};

class WorldOutputAccessible final : public QAccessibleWidget, public QAccessibleTextInterface
{
	public:
		explicit WorldOutputAccessible(WorldOutputCanvas *widget)
		    : QAccessibleWidget(widget, QAccessible::Terminal, QStringLiteral("World output"))
		{
			if (WorldView *view = widget ? widget->worldView() : nullptr)
				view->primeAccessibleOutputTextState();
		}

		void *interface_cast(const QAccessible::InterfaceType type) override
		{
			if (type == QAccessible::TextInterface)
				return static_cast<QAccessibleTextInterface *>(this);
			return QAccessibleWidget::interface_cast(type);
		}

		[[nodiscard]] QString text(const QAccessible::Text type) const override
		{
			if (type == QAccessible::Name)
			{
				return QStringLiteral("World output");
			}
			if (type == QAccessible::Value)
			{
				const WorldView *view = worldView();
				if (!view)
					return {};
				const WorldView::NativeOutputRenderLines &lines = view->nativeOutputRenderLines();
				return view->accessibleOutputText(lines, 0, view->accessibleOutputCharacterCount(lines));
			}
			return QAccessibleWidget::text(type);
		}

		[[nodiscard]] QAccessible::State state() const override
		{
			QAccessible::State state = QAccessibleWidget::state();
			state.readOnly           = true;
			state.multiLine          = true;
			state.selectableText     = true;
			return state;
		}

		void selection(int selectionIndex, int *startOffset, int *endOffset) const override
		{
			if (startOffset)
				*startOffset = 0;
			if (endOffset)
				*endOffset = 0;
			if (selectionIndex != 0)
				return;

			int              startLine   = 0;
			int              startColumn = 0;
			int              endLine     = 0;
			int              endColumn   = 0;
			const WorldView *view        = worldView();
			if (!view || !view->nativeOutputSelectionBounds(startLine, startColumn, endLine, endColumn))
				return;

			view->ensureAccessibleOutputLineIndex(view->nativeOutputRenderLines());
			const QMudAccessibleTextUtils::LineOffsetIndex &map = view->m_accessibleOutputLineIndex;
			if (startOffset)
				*startOffset = map.offsetForPosition({qMax(0, startLine - 1), qMax(0, startColumn - 1)});
			if (endOffset)
				*endOffset = map.offsetForPosition({qMax(0, endLine - 1), qMax(0, endColumn - 1)});
		}

		[[nodiscard]] int selectionCount() const override
		{
			int              startLine   = 0;
			int              startColumn = 0;
			int              endLine     = 0;
			int              endColumn   = 0;
			const WorldView *view        = worldView();
			return view && view->nativeOutputSelectionBounds(startLine, startColumn, endLine, endColumn) ? 1
			                                                                                             : 0;
		}

		void addSelection(int startOffset, int endOffset) override
		{
			setSelection(0, startOffset, endOffset);
		}

		void removeSelection(int selectionIndex) override
		{
			if (selectionIndex != 0)
				return;
			if (WorldView *view = worldView())
				view->clearNativeOutputSelection(true);
		}

		void setSelection(int selectionIndex, int startOffset, int endOffset) override
		{
			if (selectionIndex != 0)
				return;
			WorldView       *view    = worldView();
			WrapTextBrowser *browser = targetBrowser();
			if (!view || !browser)
				return;

			view->ensureAccessibleOutputLineIndex(view->nativeOutputRenderLines());
			const QMudAccessibleTextUtils::LineOffsetIndex &map = view->m_accessibleOutputLineIndex;
			const QMudAccessibleTextUtils::TextPosition     start =
			    map.positionForOffset(qMin(startOffset, endOffset));
			const QMudAccessibleTextUtils::TextPosition end =
			    map.positionForOffset(qMax(startOffset, endOffset));
			view->setNativeOutputSelection(browser, {start.line, start.column}, {end.line, end.column},
			                               false);
		}

		[[nodiscard]] int cursorPosition() const override
		{
			const WorldView *view = worldView();
			return view ? view->accessibleOutputCursorPosition() : characterCount();
		}

		void setCursorPosition(int position) override
		{
			if (WorldView *view = worldView())
				view->setAccessibleOutputCursorPosition(position);
		}

		[[nodiscard]] QString text(int startOffset, int endOffset) const override
		{
			const WorldView *view = worldView();
			return view ? view->accessibleOutputText(view->nativeOutputRenderLines(), startOffset, endOffset)
			            : QString();
		}

		[[nodiscard]] QString textBeforeOffset(const int                           offset,
		                                       const QAccessible::TextBoundaryType boundaryType,
		                                       int *startOffset, int *endOffset) const override
		{
			return boundaryText(offset, boundaryType, startOffset, endOffset,
			                    QMudAccessibleTextUtils::TextBoundaryQuery::Before);
		}

		[[nodiscard]] QString textAfterOffset(const int                           offset,
		                                      const QAccessible::TextBoundaryType boundaryType,
		                                      int *startOffset, int *endOffset) const override
		{
			return boundaryText(offset, boundaryType, startOffset, endOffset,
			                    QMudAccessibleTextUtils::TextBoundaryQuery::After);
		}

		[[nodiscard]] QString textAtOffset(const int offset, const QAccessible::TextBoundaryType boundaryType,
		                                   int *startOffset, int *endOffset) const override
		{
			return boundaryText(offset, boundaryType, startOffset, endOffset,
			                    QMudAccessibleTextUtils::TextBoundaryQuery::At);
		}

		[[nodiscard]] int characterCount() const override
		{
			const WorldView *view = worldView();
			return view ? view->accessibleOutputCharacterCount(view->nativeOutputRenderLines()) : 0;
		}

		[[nodiscard]] QRect characterRect(int offset) const override
		{
			WorldView       *view    = worldView();
			WrapTextBrowser *browser = targetBrowser();
			if (!view || !browser)
				return {};
			view->ensureAccessibleOutputLineIndex(view->nativeOutputRenderLines());
			const QMudAccessibleTextUtils::LineOffsetIndex &map = view->m_accessibleOutputLineIndex;
			if (map.isEmpty())
				return {};
			const QMudAccessibleTextUtils::TextPosition position =
			    map.positionForOffset(qBound(0, offset, map.characterCount()));

			QRect rect;
			return view->nativeOutputCharacterRect(browser, {position.line, position.column}, rect) ? rect
			                                                                                        : QRect();
		}

		[[nodiscard]] int offsetAtPoint(const QPoint &point) const override
		{
			WorldView       *view    = worldView();
			WrapTextBrowser *browser = targetBrowser();
			if (!view || !browser)
				return -1;

			WrapTextBrowser                *hitView = nullptr;
			WorldView::NativeOutputPosition position;
			if (!view->nativeOutputHitTestGlobal(point, hitView, position, nullptr, nullptr, true, true) ||
			    hitView != browser)
			{
				return -1;
			}

			view->ensureAccessibleOutputLineIndex(view->nativeOutputRenderLines());
			const QMudAccessibleTextUtils::LineOffsetIndex &map = view->m_accessibleOutputLineIndex;
			return map.offsetForPosition({position.line, position.column});
		}

		void scrollToSubstring(int startIndex, int endIndex) override
		{
			WorldView             *view    = worldView();
			const WrapTextBrowser *browser = targetBrowser();
			if (!view || !browser)
				return;

			view->ensureAccessibleOutputLineIndex(view->nativeOutputRenderLines());
			const QMudAccessibleTextUtils::LineOffsetIndex &map = view->m_accessibleOutputLineIndex;
			if (map.isEmpty())
				return;

			const int firstOffset = qBound(0, qMin(startIndex, endIndex), map.characterCount());
			const int lastOffset  = qBound(firstOffset, qMax(startIndex, endIndex), map.characterCount());
			const QMudAccessibleTextUtils::TextPosition start = map.positionForOffset(firstOffset);
			const QMudAccessibleTextUtils::TextPosition end   = map.positionForOffset(lastOffset);
			view->scrollNativeOutputRangeIntoView(browser, start.line, end.line, false);
			const WorldView::NativeOutputRenderLines &lines = view->nativeOutputRenderLines();
			view->notifyAccessibleOutputReviewRangeTarget(
			    lines, start.line, map.offsetForPosition(start), -1, -1,
			    WorldView::AccessibleOutputReviewTargetKind::Transient);
		}

		QString attributes(int offset, int *startOffset, int *endOffset) const override
		{
			if (startOffset)
				*startOffset = qBound(0, offset, characterCount());
			if (endOffset)
				*endOffset = qBound(0, offset, characterCount());
			return {};
		}

	private:
		[[nodiscard]] WorldOutputCanvas *outputCanvas() const
		{
			return dynamic_cast<WorldOutputCanvas *>(widget());
		}

		[[nodiscard]] WrapTextBrowser *targetBrowser() const
		{
			WorldView *view = worldView();
			return view ? view->accessibleOutputTargetView() : nullptr;
		}

		[[nodiscard]] WorldView *worldView() const
		{
			WorldOutputCanvas *canvas = outputCanvas();
			return canvas ? canvas->worldView() : nullptr;
		}

		[[nodiscard]] QString boundaryText(const int offset, const QAccessible::TextBoundaryType boundaryType,
		                                   int *startOffset, int *endOffset,
		                                   const QMudAccessibleTextUtils::TextBoundaryQuery query) const
		{
			const WorldView *view = worldView();
			if (!view)
				return {};
			const WorldView::NativeOutputRenderLines &lines = view->nativeOutputRenderLines();
			view->ensureAccessibleOutputLineIndex(lines);
			const QMudAccessibleTextUtils::LineOffsetIndex &index = view->m_accessibleOutputLineIndex;
			const int cursor = resolvedBoundaryOffset(offset, index.characterCount());
			const QMudAccessibleTextUtils::TextBoundaryResult result = index.boundaryText(
			    cursor, boundaryKind(boundaryType), query,
			    [&lines](const int line) -> const QString & { return lines.at(line).text; });
			if (startOffset)
				*startOffset = result.startOffset;
			if (endOffset)
				*endOffset = result.endOffset;
			return result.text;
		}

		[[nodiscard]] int resolvedBoundaryOffset(const int offset, const int characterCount) const
		{
			constexpr int kTextOffsetLength = -1;
			constexpr int kTextOffsetCaret  = -2;
			if (offset == kTextOffsetLength)
				return characterCount;
			if (offset == kTextOffsetCaret)
				return cursorPosition();
			return offset;
		}

		[[nodiscard]] static QMudAccessibleTextUtils::TextBoundaryKind
		boundaryKind(const QAccessible::TextBoundaryType boundaryType)
		{
			switch (boundaryType)
			{
			case QAccessible::CharBoundary:
				return QMudAccessibleTextUtils::TextBoundaryKind::Character;
			case QAccessible::WordBoundary:
				return QMudAccessibleTextUtils::TextBoundaryKind::Word;
			case QAccessible::SentenceBoundary:
				return QMudAccessibleTextUtils::TextBoundaryKind::Sentence;
			case QAccessible::ParagraphBoundary:
				return QMudAccessibleTextUtils::TextBoundaryKind::Paragraph;
			case QAccessible::LineBoundary:
				return QMudAccessibleTextUtils::TextBoundaryKind::Line;
			case QAccessible::NoBoundary:
				return QMudAccessibleTextUtils::TextBoundaryKind::WholeText;
			}
			return QMudAccessibleTextUtils::TextBoundaryKind::WholeText;
		}
};

namespace
{
	QAccessibleInterface *worldOutputAccessibleFactory(const QString &className, QObject *object)
	{
		Q_UNUSED(className);
		auto *widget = qobject_cast<QWidget *>(object);
		if (!widget || !widget->property(kWorldOutputAccessibleProperty).toBool())
			return nullptr;
		auto *canvas = dynamic_cast<WorldOutputCanvas *>(widget);
		return canvas ? new WorldOutputAccessible(canvas) : nullptr;
	}
} // namespace

void qmudInstallWorldOutputAccessibility()
{
	static bool installed = false;
	if (installed)
		return;
	QAccessible::installFactory(worldOutputAccessibleFactory);
	installed = true;
}

class InputTextEdit : public QPlainTextEdit
{
	public:
		explicit InputTextEdit(WorldView *view, QWidget *parent = nullptr)
		    : QPlainTextEdit(parent), m_view(view)
		{
		}

		void setViewportMarginsPublic(int left, int top, int right, int bottom)
		{
			setViewportMargins(left, top, right, bottom);
		}

		[[nodiscard]] QMargins viewportMarginsPublic() const
		{
			return viewportMargins();
		}

	protected:
		bool event(QEvent *event) override;
		void keyPressEvent(QKeyEvent *event) override;
		void mousePressEvent(QMouseEvent *event) override;
		void mouseReleaseEvent(QMouseEvent *event) override;
		void resizeEvent(QResizeEvent *event) override;
		void contextMenuEvent(QContextMenuEvent *event) override;

	private:
		WorldView *m_view{nullptr};
#ifdef Q_OS_WIN
		bool m_suppressNextAltNumpadCommit{false};
#endif
};

struct WorldView::OutputFindState
{
		QStringList                  history;
		QString                      title{QStringLiteral("Find in output buffer...")};
		QString                      lastFindText;
		bool                         matchCase{false};
		bool                         forwards{false};
		bool                         regexp{false};
		bool                         cursorValid{false};
		bool                         cursorNeedsResolution{false};
		bool                         cursorRemoved{false};
		bool                         exhausted{false};
		int                          startColumn{-1};
		int                          endColumn{-1};
		int                          currentLine{0};
		int                          gapFirstLine{0};
		int                          gapLastLineExclusive{0};
		int                          gapStartColumn{0};
		int                          gapEndColumn{0};
		bool                         gapHasColumns{false};
		NativeOutputPositionIdentity lineIdentity;
		NativeOutputSourceAnchor     startSourcePosition;
		NativeOutputSourceAnchor     endSourcePosition;
		quint64                      renderRevision{0};
		QRegularExpression           regex;
};

WorldView::WorldView(QWidget *parent) : QWidget(parent)
{
	m_nativeRenderModel = std::make_shared<WorldOutputRenderModel>();
	applyShortcutPreferences();
	auto *layout   = new QVBoxLayout(this);
	auto *splitter = new QSplitter(Qt::Vertical, this);
	m_splitter     = splitter;

	m_outputContainer = new QWidget(splitter);
	m_tooltipTimer    = new QTimer(this);
	m_tooltipTimer->setSingleShot(true);
	connect(m_tooltipTimer, &QTimer::timeout, this, &WorldView::showScheduledHotspotTooltip);
	m_hyperlinkActivationTimer = new QTimer(this);
	m_hyperlinkActivationTimer->setSingleShot(true);
	m_hyperlinkActivationTimer->setTimerType(Qt::PreciseTimer);
	connect(m_hyperlinkActivationTimer, &QTimer::timeout, this,
	        &WorldView::dispatchPendingHyperlinkActivation);
	m_selectionAutoScrollTimer = new QTimer(this);
	m_selectionAutoScrollTimer->setInterval(50);
	connect(m_selectionAutoScrollTimer, &QTimer::timeout, this,
	        &WorldView::nativeOutputSelectionAutoScrollTick);
	m_timeFadeCancelled = QDateTime::currentDateTimeUtc();
	auto *outputLayout  = new QHBoxLayout(m_outputContainer);
	outputLayout->setContentsMargins(0, 0, 0, 0);
	outputLayout->setSpacing(0);

	m_outputStack           = new QWidget(m_outputContainer);
	auto *outputStackLayout = new QGridLayout(m_outputStack);
	outputStackLayout->setContentsMargins(0, 0, 0, 0);
	outputStackLayout->setSpacing(0);

	m_outputSplitter = new QSplitter(Qt::Vertical, m_outputStack);
	m_outputSplitter->setChildrenCollapsible(true);

	m_output = new WrapTextBrowser(this, m_outputSplitter);
	m_output->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_output->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	m_liveOutput = new WrapTextBrowser(this, m_outputSplitter, true);
	m_liveOutput->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_liveOutput->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	m_nativeOutputCanvas = new WorldOutputCanvas(this, m_outputStack);
	m_nativeOutputCanvas->setObjectName(QStringLiteral("worldOutputNativeCanvas"));
	m_nativeOutputCanvas->setVisible(isVisible());

	m_defaultOutputFont = m_output->font();
	setMouseTracking(true);
	m_output->setMouseTracking(true);
	m_output->installEventFilter(this);
	if (m_output->viewport())
	{
		m_output->viewport()->setMouseTracking(true);
		m_output->viewport()->installEventFilter(this);
	}
	if (m_liveOutput)
	{
		m_liveOutput->setMouseTracking(true);
		m_liveOutput->installEventFilter(this);
		if (m_liveOutput->viewport())
		{
			m_liveOutput->viewport()->setMouseTracking(true);
			m_liveOutput->viewport()->installEventFilter(this);
		}
	}
	m_outputSplitter->addWidget(m_output);
	m_outputSplitter->addWidget(m_liveOutput);
	m_outputSplitter->setStretchFactor(0, 1);
	m_outputSplitter->setStretchFactor(1, 1);
	m_outputSplitter->setCollapsible(0, false);
	m_outputSplitter->setCollapsible(1, true);
	m_outputSplitter->setSizes(QList<int>() << 1 << 0);
	m_outputSplitter->setHandleWidth(0);
	if (AppController *app = AppController::instance(); app)
	{
		m_globalViewSettings           = &app->worldViewGlobalSettings();
		m_globalViewSettingsConnection = connect(app, &AppController::worldViewGlobalSettingsChanged, this,
		                                         &WorldView::applySharedGlobalViewSettings);
	}
	else
	{
		m_localGlobalViewSettings.splitViewDividerWidth = kDefaultSplitViewDividerWidth;
		m_globalViewSettings                            = &m_localGlobalViewSettings;
	}
	m_outputScrollBar = new QScrollBar(Qt::Vertical, m_outputContainer);
	if (m_nativeOutputCanvas)
		outputStackLayout->addWidget(m_nativeOutputCanvas, 0, 0);
	m_outputSplitter->setGeometry(m_outputStack->rect());
	m_outputSplitter->raise();
	if (m_nativeOutputCanvas)
		m_nativeOutputCanvas->raise();
	syncOutputTextVisibilityForNativeCanvas();

	outputLayout->addWidget(m_outputStack, 1);
	outputLayout->addWidget(m_outputScrollBar);
	m_outputContainer->setMouseTracking(true);
	m_outputStack->setMouseTracking(true);
	m_outputSplitter->setMouseTracking(true);
	m_outputScrollBar->setMouseTracking(true);
	m_outputContainer->installEventFilter(this);
	m_outputStack->installEventFilter(this);
	m_outputSplitter->installEventFilter(this);
	m_outputSplitter->handle(1)->installEventFilter(this);
	m_outputScrollBar->installEventFilter(this);

	m_input = new InputTextEdit(this, splitter);
	m_input->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_input->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_input->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	m_defaultInputFont = m_input->font();
	applySharedGlobalViewSettings();

	splitter->addWidget(m_outputContainer);
	splitter->addWidget(m_input);
	splitter->setStretchFactor(0, 1);
	splitter->setStretchFactor(1, 0);
	applyDefaultInputHeight(false);

	layout->addWidget(splitter);

	connect(m_input, &QPlainTextEdit::textChanged, this,
	        [this]
	        {
		        emit callbackCommandUiPresentationChanged();
		        if (m_settingText)
			        return;
		        m_inputChanged = true;
		        m_partialCommand.clear();
		        m_partialIndex = -1;
		        m_historyIndex = -1;
		        requestInputViewportSync();
		        if (m_commandInteractionEnabled && m_runtime && !m_notifyingPluginCommandChanged)
		        {
			        m_notifyingPluginCommandChanged = true;
			        m_runtime->firePluginCommandChanged();
			        m_notifyingPluginCommandChanged = false;
		        }
	        });

	if (m_output->verticalScrollBar())
	{
		QScrollBar *bar = m_output->verticalScrollBar();
		if (m_outputScrollBar)
		{
			auto syncExternal = [this, bar]
			{
				if (!m_outputScrollBar)
					return;
				QSignalBlocker block(m_outputScrollBar);
				m_outputScrollBar->setRange(bar->minimum(), bar->maximum());
				m_outputScrollBar->setPageStep(bar->pageStep());
				m_outputScrollBar->setSingleStep(outputScrollUnitsPerLine());
				m_outputScrollBar->setValue(bar->value());
			};
			connect(
			    bar, &QScrollBar::rangeChanged, this,
			    [this, bar](int min, int max)
			    {
				    if (!m_outputPresentationExposed)
					    return;
				    if (auto *const state = nativeOutputScrollStateForView(m_output); state)
				    {
					    state->minimum  = min;
					    state->maximum  = max;
					    state->pageStep = bar->pageStep();
					    state->value    = qBound(min, bar->value(), max);
					    state->valid    = true;
				    }
				    if (traceOutputBackfillEnabled())
				    {
					    qInfo().noquote()
					        << QStringLiteral(
					               "[OutputBackfill] sb-range world=%1 min=%2 max=%3 value=%4 extValue=%5")
					               .arg(traceWorldName(m_runtime))
					               .arg(min)
					               .arg(max)
					               .arg(bar ? bar->value() : -1)
					               .arg(m_outputScrollBar ? m_outputScrollBar->value() : -1);
				    }
				    if (m_outputScrollBar)
				    {
					    QSignalBlocker block(m_outputScrollBar);
					    m_outputScrollBar->setRange(min, max);
					    m_outputScrollBar->setPageStep(bar->pageStep());
					    m_outputScrollBar->setSingleStep(outputScrollUnitsPerLine());
				    }
			    });
			connect(
			    bar, &QScrollBar::valueChanged, this,
			    [this](int value)
			    {
				    if (!m_outputPresentationExposed)
					    return;
				    if (NativeOutputScrollState *const state = nativeOutputScrollStateForView(m_output))
				    {
					    state->value = value;
					    state->valid = true;
				    }
				    if (traceOutputBackfillEnabled())
				    {
					    const QScrollBar *const outputBar =
					        m_output ? m_output->verticalScrollBar() : nullptr;
					    qInfo().noquote()
					        << QStringLiteral(
					               "[OutputBackfill] sb-value world=%1 value=%2 max=%3 extBefore=%4 split=%5")
					               .arg(traceWorldName(m_runtime))
					               .arg(value)
					               .arg(outputBar ? outputBar->maximum() : -1)
					               .arg(m_outputScrollBar ? m_outputScrollBar->value() : -1)
					               .arg(m_scrollbackSplitActive ? QStringLiteral("1") : QStringLiteral("0"));
				    }
				    if (!m_outputScrollBar)
					    return;
				    QSignalBlocker block(m_outputScrollBar);
				    m_outputScrollBar->setValue(value);
				    clearNativeSelectionIfSourceViewportMissing(m_output);
				    if (!m_nativeScrollSyncInPaint)
					    requestNativeOutputRepaint();
			    });
			connect(m_outputScrollBar, &QScrollBar::valueChanged, this,
			        [this, bar](int value)
			        {
				        if (!m_outputPresentationExposed || !bar)
					        return;
				        setSemanticOutputScrollPosition(bar, value);
			        });
			connect(m_outputScrollBar, &QScrollBar::sliderPressed, this, [this] { noteUserScrollAction(); });
			connect(m_outputScrollBar, &QScrollBar::sliderMoved, this,
			        [this](int) { noteUserScrollAction(); });
			connect(m_outputScrollBar, &QScrollBar::actionTriggered, this,
			        [this](int) { noteUserScrollAction(); });
			syncExternal();
		}
		connect(bar, &QScrollBar::valueChanged, this,
		        [this](int)
		        {
			        if (m_outputPresentationExposed)
				        emit outputScrollChanged();
		        });
	}
	if (m_liveOutput && m_liveOutput->verticalScrollBar())
	{
		connect(m_liveOutput->verticalScrollBar(), &QScrollBar::valueChanged, this,
		        [this](int)
		        {
			        if (!m_outputPresentationExposed)
				        return;
			        if (NativeOutputScrollState *const state = nativeOutputScrollStateForView(m_liveOutput))
			        {
				        const QScrollBar *const bar = m_liveOutput->verticalScrollBar();
				        state->minimum              = bar->minimum();
				        state->maximum              = bar->maximum();
				        state->pageStep             = bar->pageStep();
				        state->singleStep           = bar->singleStep();
				        state->value                = bar->value();
				        state->valid                = true;
			        }
			        clearNativeSelectionIfSourceViewportMissing(m_liveOutput);
			        if (!m_nativeScrollSyncInPaint)
				        requestNativeOutputRepaint();
		        });
	}
	syncOutputScrollSingleStep();
	connect(m_input, &QPlainTextEdit::selectionChanged, this, [this] { emit inputSelectionChanged(); });
	connect(this, &WorldView::inputSelectionChanged, this, &WorldView::callbackCommandUiPresentationChanged);
	connect(this, &WorldView::outputSelectionChanged, this, &WorldView::callbackCommandUiPresentationChanged);
	connect(this, &WorldView::outputScrollChanged, this, &WorldView::callbackCommandUiPresentationChanged);
	if (m_outputSplitter)
	{
		connect(m_outputSplitter, &QSplitter::splitterMoved, this,
		        [this](int, int)
		        {
			        if (!m_scrollbackSplitActive || !m_outputSplitter)
				        return;
			        if (!m_applyingScrollbackSplitRatio)
				        captureScrollbackSplitRatio();
			        scrollViewToEnd(m_liveOutput);
			        notifySemanticOutputViewportChanged(true);
		        });
	}
}

WorldView::~WorldView()
{
	cancelPendingHyperlinkActivation();
	stopMiniWindowMouseCapture();
	hideActiveHotspotTooltip();
	disconnectRuntimePresentation();
	m_destroying = true;
}

void WorldView::setWorldName(const QString &name)
{
	setWindowTitle(name);
}

void WorldView::disconnectRuntimePresentation()
{
	if (m_runtimeRenderDeltaObserverRegistered)
	{
		Q_ASSERT(m_runtime);
		Q_ASSERT(m_runtime->m_outputRenderDeltaObserverCount > 0);
		--m_runtime->m_outputRenderDeltaObserverCount;
		m_runtimeRenderDeltaObserverRegistered = false;
	}
	for (const QMetaObject::Connection &connection : std::as_const(m_runtimePresentationConnections))
		QObject::disconnect(connection);
	m_runtimePresentationConnections.clear();
	m_runtimeOutputMutationBatchDepth                       = 0;
	m_runtimeOutputMutationBatchSuppressesDrawNotifications = false;
	m_runtimeOutputMutationBatchNeedsRebuild                = false;
	m_runtimeBatchPartialClearPending                       = false;
	m_runtimeBatchHasCompletedPartial                       = false;
	m_runtimeBatchCompletedPartialRevision                  = 0;
	m_runtimeBatchCompletedPartialLineNumber                = 0;
}

void WorldView::resetMiniWindowPresentationUpdateState()
{
	m_nativeOutputPaintPlan = {};
	m_nativeMiniWindowCoverage.clear();
	m_nativeForegroundImageCoverage = {};
	m_nativeBackgroundImageCoverage = {};
	if (++m_miniWindowPresentationUpdateGeneration == 0)
		++m_miniWindowPresentationUpdateGeneration;
	m_pendingMiniWindowPresentationEffects = {};
	m_forceMiniWindowPresentationPending   = false;
	m_wrapMarginUpdateQueued               = false;
}

void WorldView::connectRuntimePresentation()
{
	if (!m_runtime)
		return;
	disconnectRuntimePresentation();
	m_presentedIncomingReadyRevision = m_runtime->m_incomingPresentationReadyRevision;
	m_eligibleIncomingOutputRevision = m_presentedIncomingReadyRevision;
	m_eligibleIncomingDrawRevision   = m_presentedIncomingReadyRevision;
	m_presentedIncomingDrawRevision  = m_presentedIncomingReadyRevision;
	m_runtimePresentationConnections.reserve(m_commandInteractionEnabled ? 17 : 14);
	m_runtimePresentationConnections.push_back(connect(m_runtime, &WorldRuntime::incomingPresentationReady,
	                                                   this, &WorldView::presentReadyIncomingChunk,
	                                                   Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(connect(
	    m_runtime, &QObject::destroyed, this,
	    [this]
	    {
		    m_runtimeRenderDeltaObserverRegistered = false;
		    m_runtime                              = nullptr;
		    m_runtimePresentationConnections.clear();
		    m_runtimeOutputMutationBatchDepth                       = 0;
		    m_runtimeOutputMutationBatchSuppressesDrawNotifications = false;
		    m_runtimeOutputMutationBatchNeedsRebuild                = false;
		    m_runtimeBatchPartialClearPending                       = false;
		    m_runtimeBatchHasCompletedPartial                       = false;
		    m_runtimeBatchCompletedPartialRevision                  = 0;
		    m_runtimeBatchCompletedPartialLineNumber                = 0;
		    resetDrawOutputWindowNotificationState();
		    resetNativeOutputPresentationRequestState();
	    },
	    Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::outputPresentationMutationAvailable, this,
		        &WorldView::applyOutputPresentationMutation, Qt::DirectConnection));
	if (m_runtimeObserver)
	{
		++m_runtime->m_outputRenderDeltaObserverCount;
		m_runtimeRenderDeltaObserverRegistered = true;
	}
	m_runtimePresentationConnections.push_back(connect(
	    m_runtime, &WorldRuntime::outputRenderDeltaCommitted, this,
	    [this] { consumeNativeRenderCacheDelta(m_nativeRenderModel->m_nativeRenderCacheDelta); },
	    Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::outputPresentationMutationBatchBegan, this,
		        &WorldView::beginRuntimeOutputMutationBatch, Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::outputPresentationMutationBatchEnded, this,
		        &WorldView::endRuntimeOutputMutationBatch, Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::partialOutputPresentationUpdated, this,
		        &WorldView::updateRuntimePartialOutputText, Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(connect(m_runtime,
	                                                   &WorldRuntime::partialOutputPresentationCleared, this,
	                                                   &WorldView::clearPartialOutput, Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::partialOutputPresentationReserved, this,
		        &WorldView::reservePartialOutputAsRuntimeLine, Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::partialOutputPresentationCompleted, this,
		        &WorldView::completePartialOutputAsRuntimeLine, Qt::DirectConnection));
	if (!m_runtimeObserver)
	{
		m_runtimePresentationConnections.push_back(
		    connect(m_runtime, &WorldRuntime::initialOutputFreezeStateRequested, this, &WorldView::setFrozen,
			        Qt::DirectConnection));
	}
	m_runtimePresentationConnections.push_back(connect(
	    m_runtime, &WorldRuntime::runtimeSettingsApplicationRequested, this,
	    [this](const bool allowOutputRebuild)
	    {
		    if (allowOutputRebuild)
			    applyRuntimeSettings();
		    else
			    applyRuntimeSettingsWithoutOutputRebuild();
	    },
	    Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::alphaWorldOptionPresentationRequested, this,
		        &WorldView::applyAlphaWorldOptionPresentation, Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::numericWorldOptionPresentationRequested, this,
		        &WorldView::applyNumericWorldOptionPresentation, Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(connect(m_runtime, &WorldRuntime::nawsNegotiationStateChanged,
	                                                   this, &WorldView::applyNawsNegotiationPresentation,
	                                                   Qt::DirectConnection));
	m_runtimePresentationConnections.push_back(
	    connect(m_runtime, &WorldRuntime::numericWorldOptionFlagsPresentationRequested, this,
		        &WorldView::applyNumericWorldOptionFlagsPresentation, Qt::DirectConnection));
	if (m_commandInteractionEnabled)
	{
		m_runtimePresentationConnections.push_back(
		    connect(m_runtime, &WorldRuntime::drawOutputWindowCallbackActivityChanged, this,
			        &WorldView::setDrawOutputWindowCallbackActive, Qt::DirectConnection));
		m_runtimePresentationConnections.push_back(connect(
		    m_runtime, &WorldRuntime::visibleOutputPresentationRepaintRequested, this,
		    [this]
		    {
			    if (isVisible() && outputClientWidth() > 0 && outputClientHeight() > 0)
				    requestSemanticOutputRepaint(SemanticOutputRepaint::PresentationVisible, true);
		    },
		    Qt::DirectConnection));
	}

	if (m_runtime->outputPresentationMutationBatchActive())
	{
		m_runtimeOutputMutationBatchNeedsRebuild = true;
		beginRuntimeOutputMutationBatch(m_runtime->outputPresentationMutationBatchSuppressesDraw());
		if (m_nativeRenderModel->m_lastCompletedPartialRuntimeLineNumber > 0 &&
		    m_nativeRenderModel->m_nativePartialRenderLineSourceRevision ==
		        m_nativeRenderModel->m_lastCompletedPartialRevision)
		{
			m_runtimeBatchHasCompletedPartial      = true;
			m_runtimeBatchCompletedPartialRevision = m_nativeRenderModel->m_lastCompletedPartialRevision;
			m_runtimeBatchCompletedPartialLineNumber =
			    m_nativeRenderModel->m_lastCompletedPartialRuntimeLineNumber;
		}
	}
	if (m_commandInteractionEnabled)
		setDrawOutputWindowCallbackActive(m_runtime->drawOutputWindowCallbackActive());
	synchronizeRuntimePartialOutputPresentation();
}

void WorldView::synchronizeRuntimePartialOutputPresentation()
{
	if (!m_runtime)
		return;
	const QString &text = m_runtime->partialOutputPresentationText();
	if (text.isEmpty())
		clearPartialOutput();
	else
		updateRuntimePartialOutputText(text, m_runtime->partialOutputPresentationSpans(),
		                               m_runtime->partialOutputPresentationRevision());
}

void WorldView::setRuntime(WorldRuntime *runtime)
{
	persistScrollbackSplitRatio();
	m_runtimeObserver = false;
	setCommandInteractionEnabled(true);
	if (runtime && m_runtime == runtime)
	{
		if (m_runtime->view() != this)
		{
			resetNativeOutputPresentationRequestState();
			m_runtime->setView(this);
		}
		m_runtime->setOutputFrozen(m_frozen);
		connectRuntimePresentation();
		return;
	}
	resetMiniWindowPresentationUpdateState();
	if (const bool endedDragCapture = clearMiniWindowMouseCaptureState(); endedDragCapture)
		synchronizeMiniWindowLayoutPolicyChange();
	cancelPendingHyperlinkActivation();
	invalidateOutputFindCursor();

	QObject::disconnect(m_runtimeOutputConnection);
	QObject::disconnect(m_runtimeStyledOutputConnection);
	disconnectRuntimePresentation();
	if (m_runtime)
	{
		if (m_runtime->view() == this)
		{
			m_runtime->setOutputFrozen(false);
			m_runtime->setView(nullptr);
		}
	}

	m_runtimeOutputMutationBatchDepth                       = 0;
	m_runtimeOutputMutationBatchSuppressesDrawNotifications = false;
	m_runtimeOutputMutationBatchNeedsRebuild                = false;
	m_runtimeBatchPartialClearPending                       = false;
	m_runtimeBatchHasCompletedPartial                       = false;
	m_runtimeBatchCompletedPartialRevision                  = 0;
	m_runtimeBatchCompletedPartialLineNumber                = 0;
	resetDrawOutputWindowNotificationState();
	resetNativeOutputPresentationRequestState();
	m_nativeRenderModel = runtime ? runtime->m_outputRenderModel : std::make_shared<WorldOutputRenderModel>();
	resetAccessibleOutputStateForRenderModelChange();
	m_nativeConsumedRenderRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	m_nativeLayoutCacheValid       = false;
	m_nativeExactLayoutCache.clear();
	if (runtime)
	{
		// Runtime/native mode must clear stale standalone output state.
		stopIncrementalHyperlinkRestyle();
		m_pendingOutput.clear();
		m_hasPartialOutput                = false;
		m_partialOutputStart              = 0;
		m_partialOutputLength             = 0;
		m_nativeLayoutCacheValid          = false;
		m_lastQueuedOutputClientSize      = {};
		m_lastQueuedOutputClientSizeValid = false;
		clearNativeOutputSelection(true);
		m_nativeStandaloneOutputLines.clear();
		m_nativeStandaloneNextLineNumber = 1;
		m_nativePrimaryPaintState        = {};
		m_nativeLivePaintState           = {};
		clearNativeOutputScrollBlitState();
		m_miniWindowPaintBoundsValid           = false;
		m_pendingMiniWindowUnderlayDirtyRegion = {};
		m_pendingMiniWindowOverlayDirtyRegion  = {};
		m_wrapMarginReservationCacheKey.reset();
		m_wrapMarginReservationPixels = 0;
	}

	m_nativePrimaryPaintState = {};
	m_nativeLivePaintState    = {};
	clearNativeOutputScrollBlitState();
	m_miniWindowPaintBoundsValid           = false;
	m_pendingMiniWindowUnderlayDirtyRegion = {};
	m_pendingMiniWindowOverlayDirtyRegion  = {};
	m_wrapMarginReservationCacheKey.reset();
	m_wrapMarginReservationPixels                           = 0;
	m_runtimeOutputMutationBatchDepth                       = 0;
	m_runtimeOutputMutationBatchSuppressesDrawNotifications = false;
	m_runtimeOutputMutationBatchNeedsRebuild                = false;
	m_runtimeBatchPartialClearPending                       = false;
	m_runtimeBatchHasCompletedPartial                       = false;
	m_runtimeBatchCompletedPartialRevision                  = 0;
	m_runtimeBatchCompletedPartialLineNumber                = 0;
	m_runtime                                               = runtime;
	m_drawOutputWindowCallbackActive = m_runtime && m_runtime->drawOutputWindowCallbackActive();
	resetRuntimeSettingsSnapshot();
	if (m_runtime && m_runtime->outputPresentationMutationBatchActive())
		beginRuntimeOutputMutationBatch(m_runtime->outputPresentationMutationBatchSuppressesDraw());
	applyRuntimeSettings();
	if (m_runtime)
	{
		m_runtime->setView(this);
		m_runtime->setOutputFrozen(m_frozen);
		connectRuntimePresentation();
		m_runtimeOutputConnection = connect(m_runtime, &WorldRuntime::outputRequested, this,
		                                    [this](const QString &text, const bool newLine, const bool note)
		                                    {
			                                    if (note)
				                                    appendNoteText(text, newLine);
			                                    else
				                                    appendOutputText(text, newLine);
		                                    });
		m_runtimeStyledOutputConnection =
		    connect(m_runtime, &WorldRuntime::outputStyledRequested, this,
			        [this](const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
			               const bool newLine, const bool note)
			        {
			            if (note)
				            appendNoteTextStyled(text, spans, newLine);
			            else
				            appendOutputTextStyled(text, spans, newLine);
		            });
	}
	syncMiniWindowDevicePixelRatio();
}

void WorldView::setRuntimeObserver(WorldRuntime *runtime)
{
	persistScrollbackSplitRatio();
	m_runtimeObserver = runtime != nullptr;
	if (runtime != m_runtime)
		resetMiniWindowPresentationUpdateState();
	setCommandInteractionEnabled(false);
	if (runtime && m_runtime == runtime)
	{
		if (m_runtime->view() == this)
		{
			QObject::disconnect(m_runtimeOutputConnection);
			QObject::disconnect(m_runtimeStyledOutputConnection);
			m_runtime->setOutputFrozen(false);
			m_runtime->setView(nullptr);
		}
		resetDrawOutputWindowNotificationState();
		resetNativeOutputPresentationRequestState();
		connectRuntimePresentation();
		return;
	}
	cancelPendingHyperlinkActivation();
	invalidateOutputFindCursor();

	QObject::disconnect(m_runtimeOutputConnection);
	QObject::disconnect(m_runtimeStyledOutputConnection);
	disconnectRuntimePresentation();
	if (m_runtime)
	{
		if (m_runtime->view() == this)
		{
			m_runtime->setOutputFrozen(false);
			m_runtime->setView(nullptr);
		}
	}
	resetDrawOutputWindowNotificationState();
	resetNativeOutputPresentationRequestState();
	m_nativeRenderModel = runtime ? runtime->m_outputRenderModel : std::make_shared<WorldOutputRenderModel>();
	resetAccessibleOutputStateForRenderModelChange();
	m_nativeConsumedRenderRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	m_nativeLayoutCacheValid       = false;
	m_nativeExactLayoutCache.clear();

	if (runtime)
	{
		// Observer mode shares the same native-only output constraints as attached mode.
		stopIncrementalHyperlinkRestyle();
		m_pendingOutput.clear();
		m_hasPartialOutput                                      = false;
		m_partialOutputStart                                    = 0;
		m_partialOutputLength                                   = 0;
		m_nativeLayoutCacheValid                                = false;
		m_runtimeOutputMutationBatchDepth                       = 0;
		m_runtimeOutputMutationBatchSuppressesDrawNotifications = false;
		m_runtimeOutputMutationBatchNeedsRebuild                = false;
		m_runtimeBatchPartialClearPending                       = false;
		m_runtimeBatchHasCompletedPartial                       = false;
		m_runtimeBatchCompletedPartialRevision                  = 0;
		m_runtimeBatchCompletedPartialLineNumber                = 0;
		m_lastQueuedOutputClientSize                            = {};
		m_lastQueuedOutputClientSizeValid                       = false;
		clearNativeOutputSelection(true);
		m_nativeStandaloneOutputLines.clear();
		m_nativeStandaloneNextLineNumber = 1;
		m_wrapMarginReservationCacheKey.reset();
		m_wrapMarginReservationPixels = 0;
	}

	m_wrapMarginReservationCacheKey.reset();
	m_wrapMarginReservationPixels = 0;
	m_runtime                     = runtime;
	resetRuntimeSettingsSnapshot();
	if (m_runtime && m_runtime->outputPresentationMutationBatchActive())
		beginRuntimeOutputMutationBatch(m_runtime->outputPresentationMutationBatchSuppressesDraw());
	applyRuntimeSettings();
	if (m_runtime)
		connectRuntimePresentation();
}

void WorldView::setPassiveBufferView(const bool passive)
{
	if (m_commandInteractionEnabled == !passive)
		return;
	setCommandInteractionEnabled(!passive);
	if (m_runtime)
		connectRuntimePresentation();
}

void WorldView::setCommandInteractionEnabled(const bool enabled)
{
	if (m_commandInteractionEnabled != enabled)
		resetMiniWindowPresentationUpdateState();
	if (!enabled)
	{
		m_outputKeyboardReview.reset();
		setScrollbackSplitActive(false);
		cancelPendingHyperlinkActivation();
		if (const bool endedDragCapture = clearMiniWindowMouseCaptureState(); endedDragCapture)
			synchronizeMiniWindowLayoutPolicyChange();
		m_hoverWindowName.clear();
		clearPendingHotspotTooltip();
		clearHotspotCursor();
	}
	m_commandInteractionEnabled = enabled;
	requestNativeOutputRepaint();
	if (m_runtimeObserver && m_frozen)
		setFrozen(false);

	if (!m_input)
		return;
	if (!enabled && m_input->hasFocus())
	{
		if (WrapTextBrowser *output = activeOutputView())
			output->setFocus(Qt::OtherFocusReason);
	}
	m_input->setFocusPolicy(enabled ? Qt::StrongFocus : Qt::NoFocus);
	m_input->setEnabled(enabled);
	m_input->setVisible(enabled);
	if (enabled)
		updateInputHeight();
}

QVector<QPair<QString, QString>> WorldView::parseMxpContextMenuActions(const QString &rawHref,
                                                                       const QString &rawHint)
{
	const QString decodedHref = decodeMxpMenuText(rawHref).trimmed();
	if (decodedHref.isEmpty())
		return {};

	QStringList actionParts = decodedHref.split(QLatin1Char('|'), Qt::KeepEmptyParts);
	QStringList actions;
	actions.reserve(actionParts.size());
	for (const QString &part : actionParts)
	{
		const QString trimmed = part.trimmed();
		if (!trimmed.isEmpty())
			actions.push_back(trimmed);
	}
	if (actions.isEmpty())
		return {};

	const QString decodedHint = decodeMxpMenuText(rawHint).trimmed();
	QStringList   hints;
	if (!decodedHint.isEmpty())
		hints = decodedHint.split(QLatin1Char('|'), Qt::KeepEmptyParts);

	while (!hints.isEmpty() && hints.size() > actions.size())
		hints.removeFirst();

	constexpr int                    kMaxMxpContextActions = 32;
	QVector<QPair<QString, QString>> result;
	result.reserve(qMin(actions.size(), kMaxMxpContextActions));

	for (int i = 0; i < actions.size() && i < kMaxMxpContextActions; ++i)
	{
		const QString &action = actions.at(i);
		QString        label;
		if (i < hints.size())
			label = hints.at(i).trimmed();
		if (label.isEmpty())
			label = action;
		label.replace(QStringLiteral("&"), QStringLiteral("&&"));
		result.push_back({action, label});
	}

	return result;
}

void WorldView::updateNativeSurfaceCoverage(NativeSurfaceCoverageCache &cache, const QImage &source,
                                            const QRect &drawRect, const bool scaled, const bool tiled,
                                            const std::optional<QRgb> colourKey) const
{
	if (source.isNull())
	{
		cache = {};
		return;
	}
	if (cache.sourceKey != source.cacheKey() || cache.colourKey != colourKey)
	{
		cache.sourceKey         = source.cacheKey();
		cache.colourKey         = colourKey;
		cache.placementValid    = false;
		cache.sourceFullyOpaque = false;
		if (colourKey)
		{
			const QImage mask = source.createMaskFromColor(*colourKey, Qt::MaskInColor);
			if (mask.isNull())
			{
				cache.sourceCoverage = QRegion(source.rect());
				cache.sourceOpaque   = {};
			}
			else
			{
				cache.sourceCoverage = QRegion(QBitmap::fromImage(mask));
				cache.sourceOpaque   = cache.sourceCoverage;
				cache.sourceFullyOpaque =
				    cache.sourceOpaque.rectCount() == 1 && cache.sourceOpaque.boundingRect() == source.rect();
			}
		}
		else if (!source.hasAlphaChannel())
		{
			cache.sourceCoverage    = QRegion(source.rect());
			cache.sourceOpaque      = cache.sourceCoverage;
			cache.sourceFullyOpaque = true;
		}
		else
		{
			const bool   highPrecision = source.depth() > 32;
			const QImage pixels = source.convertToFormat(highPrecision ? QImage::Format_RGBA64_Premultiplied
			                                                           : QImage::Format_ARGB32_Premultiplied);
			QImage       covered(source.size(), QImage::Format_MonoLSB);
			QImage       opaque(source.size(), QImage::Format_MonoLSB);
			if (pixels.isNull() || covered.isNull() || opaque.isNull())
			{
				cache.sourceCoverage = QRegion(source.rect());
				cache.sourceOpaque   = {};
			}
			else
			{
				const QList<QRgb> palette{qRgb(255, 255, 255), qRgb(0, 0, 0)};
				covered.setColorTable(palette);
				opaque.setColorTable(palette);
				covered.fill(0);
				opaque.fill(0);
				bool fullyCovered = true;
				bool fullyOpaque  = true;
				for (int y = 0; y < pixels.height(); ++y)
				{
					const auto *row        = reinterpret_cast<const QRgb *>(pixels.constScanLine(y));
					const auto *wideRow    = reinterpret_cast<const QRgba64 *>(pixels.constScanLine(y));
					uchar      *coveredRow = covered.scanLine(y);
					uchar      *opaqueRow  = opaque.scanLine(y);
					for (int x = 0; x < pixels.width(); ++x)
					{
						const int  alpha = highPrecision ? wideRow[x].alpha() : qAlpha(row[x]);
						const auto bit   = static_cast<uchar>(1U << (x & 7));
						if (alpha != 0)
							coveredRow[x >> 3] |= bit;
						else
							fullyCovered = false;
						if (alpha == (highPrecision ? 65535 : 255))
							opaqueRow[x >> 3] |= bit;
						else
							fullyOpaque = false;
					}
				}
				cache.sourceFullyOpaque = fullyOpaque;
				cache.sourceCoverage =
				    fullyCovered ? QRegion(source.rect()) : QRegion(QBitmap::fromImage(covered));
				cache.sourceOpaque =
				    fullyOpaque ? QRegion(source.rect()) : QRegion(QBitmap::fromImage(opaque));
			}
		}
	}

	const QRect clientRect(QPoint(0, 0), m_outputStack ? m_outputStack->size() : size());
	const qreal sourceRatio = source.devicePixelRatio();
	const qreal displayRatio =
	    m_nativeOutputCanvas ? m_nativeOutputCanvas->devicePixelRatioF() : devicePixelRatioF();
	if (cache.placementValid && cache.drawRect == drawRect && cache.clientRect == clientRect &&
	    cache.sourceRatio == sourceRatio && cache.displayRatio == displayRatio && cache.scaled == scaled &&
	    cache.tiled == tiled)
		return;

	cache.drawRect       = drawRect;
	cache.clientRect     = clientRect;
	cache.sourceRatio    = sourceRatio;
	cache.displayRatio   = displayRatio;
	cache.scaled         = scaled;
	cache.tiled          = tiled;
	cache.placementValid = true;
	cache.coverage       = {};
	cache.opaque         = {};
	if (drawRect.isEmpty() || cache.sourceCoverage.isEmpty())
		return;

	const QSize tileSize = imageLogicalSize(source);
	const qreal scaleX   = scaled ? static_cast<qreal>(drawRect.width()) / source.width() : 1.0 / sourceRatio;
	const qreal scaleY = scaled ? static_cast<qreal>(drawRect.height()) / source.height() : 1.0 / sourceRatio;
	const bool  filtered  = !cache.sourceFullyOpaque && (scaled || !qFuzzyCompare(sourceRatio, displayRatio));
	const auto  mapRegion = [&](const QRegion &region, const bool opaque)
	{
		QRegion result;
		for (QRect part : region)
		{
			if (filtered)
				part = (opaque ? part.adjusted(1, 1, -1, -1) : part.adjusted(-1, -1, 1, 1))
				           .intersected(source.rect());
			if (part.isEmpty())
				continue;
			const qreal left   = part.left() * scaleX;
			const qreal top    = part.top() * scaleY;
			const qreal right  = (part.right() + 1) * scaleX;
			const qreal bottom = (part.bottom() + 1) * scaleY;
			const int   x1     = static_cast<int>(opaque ? std::ceil(left) : std::floor(left));
			const int   y1     = static_cast<int>(opaque ? std::ceil(top) : std::floor(top));
			const int   x2     = static_cast<int>(opaque ? std::floor(right) : std::ceil(right));
			const int   y2     = static_cast<int>(opaque ? std::floor(bottom) : std::ceil(bottom));
			if (x2 > x1 && y2 > y1)
				result += QRect(x1, y1, x2 - x1, y2 - y1);
		}
		return result;
	};
	const QRegion coveredTile = mapRegion(cache.sourceCoverage, false);
	const QRegion opaqueTile  = mapRegion(cache.sourceOpaque, true);
	if (!tiled)
	{
		cache.coverage = coveredTile.translated(drawRect.topLeft()).intersected(clientRect);
		cache.opaque   = opaqueTile.translated(drawRect.topLeft()).intersected(clientRect);
		return;
	}

	if (tileSize.isEmpty())
		return;
	const QRect tileRect(QPoint(0, 0), tileSize);
	const bool  coveredEverywhere = coveredTile.rectCount() == 1 && coveredTile.boundingRect() == tileRect;
	const bool  opaqueEverywhere  = opaqueTile.rectCount() == 1 && opaqueTile.boundingRect() == tileRect;
	if (coveredEverywhere)
		cache.coverage = QRegion(clientRect);
	if (opaqueEverywhere)
		cache.opaque = QRegion(clientRect);
	if (coveredEverywhere && opaqueEverywhere)
		return;
	for (int y = 0; y < clientRect.height(); y += tileSize.height())
		for (int x = 0; x < clientRect.width(); x += tileSize.width())
		{
			if (!coveredEverywhere)
				cache.coverage += coveredTile.translated(x, y).intersected(clientRect);
			if (!opaqueEverywhere)
				cache.opaque += opaqueTile.translated(x, y).intersected(clientRect);
		}
}

void WorldView::synchronizePendingMiniWindowPresentation()
{
	if (m_outputProjectionActive || m_synchronizingMiniWindowPresentation || !m_wrapMarginUpdateQueued)
		return;
	QScopedValueRollback synchronizing(m_synchronizingMiniWindowPresentation, true);
	const auto           effects = std::exchange(m_pendingMiniWindowPresentationEffects, {});
	QScopedValueRollback forcePresentation(m_forceOutputPresentation,
	                                       m_forceOutputPresentation ||
	                                           std::exchange(m_forceMiniWindowPresentationPending, false));
	m_wrapMarginUpdateQueued = false;
	if (effects.testFlag(MiniWindowChangeEffect::Layout))
		updateWrapMargin();
	refreshMiniWindows();
}

void WorldView::prepareNativeOutputPaintPlan() const
{
	if (m_outputProjectionActive || m_preparingNativeOutputPaintPlan || !m_nativeOutputCanvas)
		return;
	QScopedValueRollback preparing(m_preparingNativeOutputPaintPlan, true);
	const_cast<WorldView *>(this)->synchronizePendingMiniWindowPresentation();
	const MiniWindowPaintBoundsSnapshot state = miniWindowPaintBoundsSnapshot();
	if (m_nativeOutputPaintPlan.valid && m_nativeOutputPaintPlan.state == state)
		return;
	refreshMiniWindows();
	if (!m_nativeOutputPaintPlan.valid || m_nativeOutputPaintPlan.state != state)
		m_nativeOutputPaintPlan = buildNativeOutputPaintPlan(state);
}

WorldView::NativeOutputPaintPlan
WorldView::buildNativeOutputPaintPlan(const MiniWindowPaintBoundsSnapshot &state) const
{
	NativeOutputPaintPlan plan;
	plan.state = state;
	const QRect  clientRect(QPoint(0, 0), state.clientSize);
	const QImage background    = m_runtime ? m_runtime->backgroundImage() : QImage();
	const QImage foreground    = m_runtime && state.interactive ? m_runtime->foregroundImage() : QImage();
	const QRect backgroundRect = state.backgroundImageMode == 13
	                                 ? clientRect
	                                 : positionImageRect(background.size(), state.clientSize, state.ownerSize,
	                                                     state.backgroundImageMode);
	const QRect foregroundRect = state.foregroundImageMode == 13
	                                 ? clientRect
	                                 : positionImageRect(foreground.size(), state.clientSize, state.ownerSize,
	                                                     state.foregroundImageMode);
	for (auto it = m_nativeMiniWindowCoverage.begin(); it != m_nativeMiniWindowCoverage.end();)
		if (!m_runtime || !m_runtime->miniWindow(it.key()))
			it = m_nativeMiniWindowCoverage.erase(it);
		else
			++it;

	const auto fullyCovered = [](const QRect &bounds, const QRegion &above)
	{
		return !bounds.isEmpty() && above.boundingRect().contains(bounds) &&
		       QRegion(bounds).subtracted(above).isEmpty();
	};
	QRegion foregroundOpaque;
	QRegion underneathOpaque;
	plan.windows.reserve(state.order.size());
	for (const bool underneath : {false, true})
	{
		QRegion above = underneath ? foregroundOpaque : QRegion();
		for (auto it = state.order.crbegin(); it != state.order.crend(); ++it)
		{
			const auto found = state.windows.constFind(*it);
			if (found == state.windows.cend() || found->underneath != underneath)
				continue;
			MiniWindow *window = m_runtime ? m_runtime->miniWindowMutable(*it) : nullptr;
			if (!window || window->runtimeId != found->runtimeId)
				continue;
			NativeMiniWindowPaintEntry entry;
			entry.name       = *it;
			entry.runtimeId  = found->runtimeId;
			entry.underneath = underneath;
			if (!fullyCovered(found->bounds, above))
			{
				NativeSurfaceCoverageCache &coverage = m_nativeMiniWindowCoverage[*it];
				updateNativeSurfaceCoverage(
				    coverage, window->backingSurface(), found->drawRect, found->scaled, found->tiled,
				    found->transparent ? std::optional<QRgb>(found->transparentKey) : std::nullopt);
				entry.visible = coverage.coverage.subtracted(above);
				above += coverage.opaque;
				if (underneath)
					plan.stationaryBackground += entry.visible.boundingRect();
				else
					plan.stationaryForeground += entry.visible.boundingRect();
			}
			plan.windows.push_back(std::move(entry));
		}
		if (!underneath)
		{
			if (fullyCovered(foregroundRect.intersected(clientRect), above))
			{
				m_nativeForegroundImageCoverage.placementValid = false;
				m_nativeForegroundImageCoverage.coverage       = {};
				m_nativeForegroundImageCoverage.opaque         = {};
			}
			else
				updateNativeSurfaceCoverage(m_nativeForegroundImageCoverage, foreground, foregroundRect,
				                            state.foregroundImageMode != 13, state.foregroundImageMode == 13);
			plan.foregroundImageVisible = m_nativeForegroundImageCoverage.coverage.subtracted(above);
			plan.foregroundBaseVisible =
			    QRegion(clientRect).subtracted(above).subtracted(m_nativeForegroundImageCoverage.opaque);
			foregroundOpaque = above.united(m_nativeForegroundImageCoverage.opaque);
			plan.stationaryForeground += plan.foregroundImageVisible.boundingRect();
			if (state.opaqueBleedBackground)
				foregroundOpaque = QRegion(clientRect);
		}
		else
			underneathOpaque = above.subtracted(foregroundOpaque);
	}
	std::ranges::reverse(plan.windows);
	const QRegion backgroundAbove = underneathOpaque.united(foregroundOpaque);
	if (fullyCovered(backgroundRect.intersected(clientRect), backgroundAbove))
	{
		m_nativeBackgroundImageCoverage.placementValid = false;
		m_nativeBackgroundImageCoverage.coverage       = {};
		m_nativeBackgroundImageCoverage.opaque         = {};
	}
	else
		updateNativeSurfaceCoverage(m_nativeBackgroundImageCoverage, background, backgroundRect,
		                            state.backgroundImageMode != 13, state.backgroundImageMode == 13);
	plan.foregroundOpaque       = foregroundOpaque;
	plan.baseVisible            = QRegion(clientRect).subtracted(foregroundOpaque);
	plan.underlayOpaque         = underneathOpaque;
	plan.backgroundImageVisible = m_nativeBackgroundImageCoverage.coverage.subtracted(backgroundAbove);
	plan.backgroundImageOpaque  = m_nativeBackgroundImageCoverage.opaque;
	plan.stationaryBackground += plan.backgroundImageVisible.boundingRect();
	plan.valid = true;
	return plan;
}

WorldView::MiniWindowPaintBoundsSnapshot WorldView::miniWindowPaintBoundsSnapshot() const
{
	MiniWindowPaintBoundsSnapshot snapshot;
	snapshot.clientSize = m_outputStack ? m_outputStack->size() : size();
	snapshot.ownerSize  = size();
	snapshot.devicePixelRatio =
	    m_nativeOutputCanvas ? m_nativeOutputCanvas->devicePixelRatioF() : devicePixelRatioF();
	snapshot.interactive = m_commandInteractionEnabled;
	snapshot.bleedBackground =
	    m_runtime && m_commandInteractionEnabled && m_globalViewSettings->bleedBackground;
	snapshot.opaqueBleedBackground =
	    snapshot.bleedBackground && (!m_outputBackground.isValid() || m_outputBackground.alpha() == 255);
	snapshot.foregroundBaseColour =
	    snapshot.bleedBackground ? (m_outputBackground.isValid() ? m_outputBackground.rgba() : qRgb(0, 0, 0))
		                         : 0;
	if (!m_runtime)
		return snapshot;

	const QImage backgroundImage = m_runtime->backgroundImage();
	const QImage foregroundImage = m_commandInteractionEnabled ? m_runtime->foregroundImage() : QImage();
	snapshot.backgroundImageKey  = backgroundImage.cacheKey();
	snapshot.foregroundImageKey  = foregroundImage.cacheKey();
	snapshot.backgroundImageMode = m_runtime->backgroundImageMode();
	snapshot.foregroundImageMode = m_commandInteractionEnabled ? m_runtime->foregroundImageMode() : 0;
	if (!m_commandInteractionEnabled)
		return snapshot;

	const QRect clientRect(QPoint(0, 0), snapshot.clientSize);
	if (m_runtime->view() == this)
		m_runtime->synchronizeMiniWindowLayout(snapshot.clientSize, snapshot.ownerSize);
	const auto windows = m_runtime->sortedMiniWindowsMutable();
	snapshot.windows.reserve(windows.size());
	for (const MiniWindow *window : windows)
	{
		if (!window || !window->show || window->temporarilyHide || window->backingSurfaceIsNull())
			continue;

		QRect windowBounds;
		if ((window->flags & kMiniWindowAbsoluteLocation) == 0 && window->position == 13)
		{
			windowBounds = clientRect;
		}
		else if (((window->flags & kMiniWindowAbsoluteLocation) == 0 && window->position >= 0 &&
		          window->position <= 3) ||
		         ((window->flags & kMiniWindowAbsoluteLocation) != 0 && hasScaledAbsoluteRect(window)))
		{
			windowBounds = window->rect;
		}
		else
		{
			windowBounds = QRect(window->rect.topLeft(), imageLogicalSize(window->backingSurface()));
		}

		const QRect drawRect = windowBounds;
		windowBounds         = windowBounds.intersected(clientRect);
		if (windowBounds.isEmpty())
			continue;

		const bool           underneath  = (window->flags & kMiniWindowDrawUnderneath) != 0;
		const bool           transparent = (window->flags & kMiniWindowTransparent) != 0;
		MiniWindowPaintState state;
		state.runtimeId       = window->runtimeId;
		state.surfaceRevision = window->backingSurfaceRevision();
		state.bounds          = windowBounds;
		state.drawRect        = drawRect;
		state.sourceKey       = window->backingSurface().cacheKey();
		state.tiled           = (window->flags & kMiniWindowAbsoluteLocation) == 0 && window->position == 13;
		state.scaled =
		    (((window->flags & kMiniWindowAbsoluteLocation) == 0 && window->position >= 0 &&
			  window->position <= 3) ||
			 ((window->flags & kMiniWindowAbsoluteLocation) != 0 && hasScaledAbsoluteRect(window)));
		state.transparentKey   = transparent ? window->background.rgb() : 0;
		state.position         = window->position;
		state.zOrder           = window->zOrder;
		state.absoluteLocation = (window->flags & kMiniWindowAbsoluteLocation) != 0;
		state.underneath       = underneath;
		state.transparent      = transparent;
		snapshot.windows.insert(window->name, state);
		snapshot.order.push_back(window->name);
	}
	return snapshot;
}

void WorldView::refreshMiniWindows(const bool forceFullRepaint) const
{
	if (!m_commandInteractionEnabled)
		return;
	if (m_nativeOutputCanvas && m_nativeOutputCanvas->isVisible())
	{
		const MiniWindowPaintBoundsSnapshot  currentBounds = miniWindowPaintBoundsSnapshot();
		std::optional<NativeOutputPaintPlan> previousPlan;
		if (!m_nativeOutputPaintPlan.valid || m_nativeOutputPaintPlan.state != currentBounds)
		{
			previousPlan            = std::move(m_nativeOutputPaintPlan);
			m_nativeOutputPaintPlan = buildNativeOutputPaintPlan(currentBounds);
		}

		const QRect canvasRect(QPoint(0, 0), currentBounds.clientSize);
		const bool  imageStateChanged =
		    m_miniWindowPaintBoundsValid &&
		    (m_miniWindowPaintBounds.backgroundImageKey != currentBounds.backgroundImageKey ||
			 m_miniWindowPaintBounds.foregroundImageKey != currentBounds.foregroundImageKey ||
			 m_miniWindowPaintBounds.backgroundImageMode != currentBounds.backgroundImageMode ||
			 m_miniWindowPaintBounds.foregroundImageMode != currentBounds.foregroundImageMode);
		const bool layoutStateChanged =
		    m_miniWindowPaintBoundsValid &&
		    (m_miniWindowPaintBounds.clientSize != currentBounds.clientSize ||
			 m_miniWindowPaintBounds.ownerSize != currentBounds.ownerSize ||
			 m_miniWindowPaintBounds.devicePixelRatio != currentBounds.devicePixelRatio);
		const bool fullRepaint =
		    forceFullRepaint || !m_miniWindowPaintBoundsValid || imageStateChanged || layoutStateChanged ||
		    !m_runtime || m_miniWindowPaintBounds.bleedBackground != currentBounds.bleedBackground ||
		    m_miniWindowPaintBounds.foregroundBaseColour != currentBounds.foregroundBaseColour ||
		    m_miniWindowPaintBounds.interactive != currentBounds.interactive;

		if (fullRepaint)
		{
			m_pendingMiniWindowUnderlayDirtyRegion = QRegion(canvasRect);
			m_pendingMiniWindowOverlayDirtyRegion  = QRegion(canvasRect);
			if (forceFullRepaint || !shouldDeferIncomingPresentation())
				requestNativeOutputRepaint();
			m_miniWindowPaintBounds      = currentBounds;
			m_miniWindowPaintBoundsValid = true;
			return;
		}

		QRegion    underlayDirty;
		QRegion    overlayDirty;
		const auto appendDamage = [&](const QString &name, const MiniWindowPaintState &state, const bool old)
		{
			const NativeOutputPaintPlan &plan = old && previousPlan ? *previousPlan : m_nativeOutputPaintPlan;
			QRegion                      visible(state.bounds);
			if (plan.valid)
				for (const auto &entry : plan.windows)
					if (entry.name == name && entry.runtimeId == state.runtimeId)
					{
						visible = entry.visible;
						break;
					}
			if (state.underneath)
				underlayDirty += visible;
			else
				overlayDirty += visible;
		};
		for (auto previous = m_miniWindowPaintBounds.windows.cbegin();
		     previous != m_miniWindowPaintBounds.windows.cend(); ++previous)
		{
			const auto current = currentBounds.windows.constFind(previous.key());
			if (current != currentBounds.windows.cend() && current.value() == previous.value())
				continue;
			appendDamage(previous.key(), previous.value(), true);
			if (current != currentBounds.windows.cend())
				appendDamage(current.key(), current.value(), false);
		}
		for (auto current = currentBounds.windows.cbegin(); current != currentBounds.windows.cend();
		     ++current)
		{
			if (!m_miniWindowPaintBounds.windows.contains(current.key()))
				appendDamage(current.key(), current.value(), false);
		}
		underlayDirty = expandedMiniWindowDirtyRegion(underlayDirty, canvasRect);
		overlayDirty  = expandedMiniWindowDirtyRegion(overlayDirty, canvasRect);
		if (!underlayDirty.isEmpty())
		{
			m_pendingMiniWindowUnderlayDirtyRegion =
			    m_pendingMiniWindowUnderlayDirtyRegion.united(underlayDirty);
		}
		if (!overlayDirty.isEmpty())
		{
			m_pendingMiniWindowOverlayDirtyRegion =
			    m_pendingMiniWindowOverlayDirtyRegion.united(overlayDirty);
		}
		m_pendingMiniWindowUnderlayDirtyRegion &= m_nativeOutputPaintPlan.baseVisible;
		m_miniWindowPaintBounds      = currentBounds;
		m_miniWindowPaintBoundsValid = true;
		if (!shouldDeferIncomingPresentation() && !m_pendingMiniWindowUnderlayDirtyRegion.isEmpty())
			requestNativeOutputRepaintRegion(m_pendingMiniWindowUnderlayDirtyRegion);
		if (!shouldDeferIncomingPresentation() && !m_pendingMiniWindowOverlayDirtyRegion.isEmpty())
			requestNativeOutputRepaintRegion(m_pendingMiniWindowOverlayDirtyRegion);
		return;
	}
	m_nativeOutputPaintPlan.valid = false;
	if (forceFullRepaint || !shouldDeferIncomingPresentation())
		requestNativeOutputRepaint();
}

void WorldView::onMiniWindowsChanged(const MiniWindowChangeEffects effects)
{
	if (!m_commandInteractionEnabled)
		return;
	m_pendingMiniWindowPresentationEffects |= effects;
	m_forceMiniWindowPresentationPending |=
	    !m_runtime || m_runtime->m_currentIncomingPresentationChunk.isNull();
	if (effects.testFlag(MiniWindowChangeEffect::Layout))
		m_wrapMarginReservationCacheKey.reset();
	if (m_wrapMarginUpdateQueued)
		return;
	m_wrapMarginUpdateQueued       = true;
	const quint64 updateGeneration = m_miniWindowPresentationUpdateGeneration;
	QMetaObject::invokeMethod(
	    this,
	    [this, updateGeneration]
	    {
		    if (updateGeneration != m_miniWindowPresentationUpdateGeneration || !m_wrapMarginUpdateQueued)
			    return;
		    synchronizePendingMiniWindowPresentation();
	    },
	    Qt::QueuedConnection);
}

void WorldView::synchronizeMiniWindowLayoutPolicyChange(const bool forceFullRepaint)
{
	if (!m_commandInteractionEnabled || !m_runtime || m_runtime->view() != this)
		return;
	m_wrapMarginReservationCacheKey.reset();
	updateWrapMargin();
	refreshMiniWindows(forceFullRepaint);
}

void WorldView::syncMiniWindowDevicePixelRatio() const
{
	if (!m_commandInteractionEnabled || !m_runtime)
		return;
	if (m_runtime->syncMiniWindowDevicePixelRatioForView())
		refreshMiniWindows(true);
}

QPoint WorldView::miniWindowGlobalPosition(const MiniWindow *window, int x, int y) const
{
	if (!window)
		return mapToGlobal(QPoint(0, 0));
	const QPoint local = window->rect.topLeft() + miniWindowContentToDisplay(window, QPoint(x, y));
	if (m_outputStack)
		return m_outputStack->mapToGlobal(local);
	return mapToGlobal(local);
}

bool WorldView::showWorldContextMenuAtGlobalPos(const QPoint &globalPos)
{
	WrapTextBrowser *source;
	if (m_output && m_output->viewport() &&
	    m_output->viewport()->rect().contains(m_output->viewport()->mapFromGlobal(globalPos)))
		source = m_output;
	else if (m_liveOutput && m_liveOutput->viewport() &&
	         m_liveOutput->viewport()->rect().contains(m_liveOutput->viewport()->mapFromGlobal(globalPos)))
		source = m_liveOutput;
	else
		source = m_output ? m_output : m_liveOutput;

	if (!source)
		return false;

	const QPoint         sourcePos = source->viewport()->mapFromGlobal(globalPos);
	QMenu               *menu;
	QString              href;
	QString              hint;
	NativeOutputPosition hit;
	bool                 textHit = false;
	if (nativeOutputHitTest(source, sourcePos, hit, &href, &hint, true, false, &textHit) &&
	    m_commandInteractionEnabled && m_runtime)
		m_runtime->setWordUnderMenu(textHit ? wordAtNativeOutputPosition(hit) : QString(), true);
	const QVector<QPair<QString, QString>> actions      = parseMxpContextMenuActions(href, hint);
	const bool                             hasSelection = hasOutputSelection();
	if (m_commandInteractionEnabled && !hasSelection && !actions.isEmpty())
	{
		menu = new QMenu(source);
		for (int i = 0; i < actions.size(); ++i)
		{
			const auto &entry  = actions.at(i);
			QAction    *action = menu->addAction(entry.second);
			connect(action, &QAction::triggered, this,
			        [this, actionText = entry.first] { emit hyperlinkActivated(actionText); });
			if (i == 0)
				menu->setDefaultAction(action);
		}
	}
	else
	{
		menu = new QMenu(source);
		if (QAction *copy = menu->addAction(QStringLiteral("Copy")); copy)
		{
			copy->setEnabled(hasSelection);
			connect(copy, &QAction::triggered, this, [this] { copySelection(); });
		}
		if (QAction *copyHtml = menu->addAction(QStringLiteral("Copy as HTML")); copyHtml)
		{
			copyHtml->setEnabled(hasSelection);
			connect(copyHtml, &QAction::triggered, this, [this] { copySelectionAsHtml(); });
		}
	}

	forceOpaqueMenu(menu);
	ContextMenuDismissReplayFilter replayFilter(menu);
	qApp->installEventFilter(&replayFilter);
	QAction *const selected = menu->exec(globalPos);
	qApp->removeEventFilter(&replayFilter);
	delete menu;

	if (!selected && replayFilter.hasReplayPoint())
	{
		const QPoint        replayPos = replayFilter.replayPoint();
		QPointer<WorldView> view      = this;
		QTimer::singleShot(0, qApp,
		                   [view, replayPos]
		                   {
			                   if (view)
				                   view->showContextMenuAtGlobalPos(replayPos);
		                   });
	}

	return true;
}

bool WorldView::showContextMenuAtGlobalPos(const QPoint &globalPos)
{
	if (!m_outputStack)
		return false;

	const QPoint local = mapEventToOutputStack(globalPos);
	if (m_outputStack->rect().contains(local))
	{
		if (QString hotspotId, windowName;
		    hitTestMiniWindow(local, hotspotId, windowName, true) && !hotspotId.isEmpty())
			return replayMiniWindowRightClickAtGlobalPos(globalPos);
	}

	return showWorldContextMenuAtGlobalPos(globalPos);
}

bool WorldView::replayMiniWindowRightClickAtGlobalPos(const QPoint &globalPos)
{
	if (!m_runtime || !m_outputStack)
		return false;

	const QPoint local = mapEventToOutputStack(globalPos);
	if (!m_outputStack->rect().contains(local))
		return false;

	if (QString hotspotId, windowName;
	    hitTestMiniWindow(local, hotspotId, windowName, true) && !hotspotId.isEmpty())
	{
		const Qt::KeyboardModifiers mods = QGuiApplication::keyboardModifiers();
		QMouseEvent press(QEvent::MouseButtonPress, QPointF(local), QPointF(local), QPointF(globalPos),
		                  Qt::RightButton, Qt::RightButton, mods);
		if (!handleMiniWindowMousePress(&press, false, m_outputStack))
			return false;

		QMouseEvent release(QEvent::MouseButtonRelease, QPointF(local), QPointF(local), QPointF(globalPos),
		                    Qt::RightButton, Qt::NoButton, mods);
		handleMiniWindowMouseRelease(&release, m_outputStack);
		return true;
	}
	return showWorldContextMenuAtGlobalPos(globalPos);
}

bool WorldView::isMiniWindowCaptureActive() const
{
	return !m_capturedWindowName.isEmpty();
}

bool WorldView::isMiniWindowDragCaptureActive() const
{
	return !m_capturedWindowName.isEmpty() && m_capturedMiniWindowDragActive;
}

bool WorldView::isMiniWindowScalerDisabled() const
{
	return m_globalViewSettings && m_globalViewSettings->disableMiniWindowScaler;
}

QString WorldView::geometryConstrainedMiniWindowName() const
{
	return m_geometryConstrainedMiniWindowName;
}

bool WorldView::hasLastMousePosition() const
{
	return m_hasLastMousePos;
}

QPoint WorldView::lastMousePosition() const
{
	return m_lastMousePos;
}

void WorldView::recheckMiniWindowHover()
{
	if (!m_hasLastMousePos || !m_capturedWindowName.isEmpty())
		return;

	QMouseEvent event(
	    QEvent::MouseMove, QPointF(m_lastMousePos), QPointF(m_lastMousePos),
	    QPointF(m_outputStack ? m_outputStack->mapToGlobal(m_lastMousePos) : mapToGlobal(m_lastMousePos)),
	    Qt::NoButton, Qt::NoButton, Qt::NoModifier);
	handleMiniWindowMouseMove(&event, m_outputStack ? m_outputStack : this, false);
}

void WorldView::recheckMiniWindowHoverForAddedHotspots(const MiniWindowHotspotInstanceMap &addedHotspots)
{
	if (!m_runtime || !m_outputStack || !m_hasLastMousePos || !m_capturedWindowName.isEmpty())
		return;

	bool pointerInsideAffectedWindow = false;
	for (auto windowIt = addedHotspots.cbegin(); windowIt != addedHotspots.cend(); ++windowIt)
	{
		const MiniWindow *window = m_runtime->miniWindow(windowIt.key());
		if (!window || windowIt->isEmpty() || !window->show || window->temporarilyHide ||
		    (window->flags & (kMiniWindowDrawUnderneath | kMiniWindowIgnoreMouse)) ||
		    window->rect.width() <= 0 || window->rect.height() <= 0 || !window->rect.contains(m_lastMousePos))
			continue;
		pointerInsideAffectedWindow = true;
		break;
	}
	if (!pointerInsideAffectedWindow)
		return;

	QMouseEvent event(QEvent::MouseMove, QPointF(m_lastMousePos), QPointF(m_lastMousePos),
	                  QPointF(m_outputStack->mapToGlobal(m_lastMousePos)), Qt::NoButton, Qt::NoButton,
	                  Qt::NoModifier);
	handleMiniWindowMouseMove(&event, m_outputStack, false, &addedHotspots);
}

bool WorldView::isScrollbackSplitActive() const
{
	return m_scrollbackSplitActive;
}

void WorldView::collapseScrollbackSplitToLiveOutput()
{
	if (!m_scrollbackSplitActive)
		return;
	setScrollbackSplitActive(false);
}

WorldRuntime *WorldView::runtime() const
{
	return m_runtime;
}

void WorldView::setNoEcho(bool enabled)
{
	if (m_noEchoOff)
		m_noEcho = false;
	else
		m_noEcho = enabled;
}

void WorldView::setFrozen(bool frozen)
{
	if (m_runtimeObserver)
		frozen = false;
	if (m_frozen == frozen)
		return;
	m_frozen = frozen;
	if (m_frozen)
	{
		m_timeFadeCancelled = QDateTime::currentDateTimeUtc();
		if (m_fadeTimer)
			m_fadeTimer->stop();
	}
	if (m_commandInteractionEnabled && m_runtime)
		m_runtime->setOutputFrozen(m_frozen);
	emit freezeStateChanged(m_frozen);
	if (!m_frozen)
	{
		if (m_runtime)
		{
			restoreOutputFromPersistedLines(m_runtime->lines());
			synchronizeRuntimePartialOutputPresentation();
			m_pendingOutput.clear();
		}
		else if (!m_pendingOutput.isEmpty())
		{
			m_flushingPending                    = true;
			const QVector<PendingOutput> pending = m_pendingOutput;
			m_pendingOutput.clear();
			for (const PendingOutput &entry : pending)
			{
				if (entry.injectBreakBeforeRender)
					commitPendingInlineInputBreak();
				appendOutputTextInternal(entry.text, entry.newLine, false, entry.flags, entry.spans);
			}
			m_flushingPending = false;
		}
	}
	if (m_fadeEnabled)
		requestNativeOutputRepaint();
}

bool WorldView::isFrozen() const
{
	return m_frozen;
}

int WorldView::lastGoToLine() const
{
	return m_lastGoToLine;
}

void WorldView::setLastGoToLine(const int line)
{
	m_lastGoToLine = qMax(1, line);
}

void WorldView::noteUserScrollAction()
{
	clearNativePrimaryViewportAnchor();
	m_timeFadeCancelled = QDateTime::currentDateTimeUtc();
	if (m_fadeEnabled)
		requestNativeOutputRepaint();
	if (!m_autoPause || !m_outputScrollBar)
		return;
	syncOutputScrollbackReviewState();
}

bool WorldView::setSemanticOutputScrollPosition(QScrollBar *bar, const int target,
                                                const bool preserveDuringCallbackSuppression)
{
	if (!bar)
		return false;
	WrapTextBrowser *const view =
	    bar == (m_output ? m_output->verticalScrollBar() : nullptr)
	        ? m_output
	        : (bar == (m_liveOutput ? m_liveOutput->verticalScrollBar() : nullptr) ? m_liveOutput : nullptr);
	if (view == m_output)
		clearNativePrimaryViewportAnchor();
	NativeOutputScrollState *const state = nativeOutputScrollStateForView(view);
	if (!m_outputPresentationExposed && state && state->valid)
	{
		const int previousPosition = state->value;
		state->value               = qBound(state->minimum, target, state->maximum);
		if (state->value == previousPosition)
			return false;
		if (view == m_output)
			emit outputScrollChanged();
		notifySemanticOutputViewportChanged(preserveDuringCallbackSuppression);
		return true;
	}

	const int previousPosition = bar->value();
	bar->setValue(qBound(bar->minimum(), target, bar->maximum()));
	if (state)
	{
		state->minimum    = bar->minimum();
		state->maximum    = bar->maximum();
		state->pageStep   = qMax(1, bar->pageStep());
		state->singleStep = qMax(1, bar->singleStep());
		state->value      = bar->value();
		state->valid      = true;
	}
	if (bar->value() == previousPosition)
		return false;

	notifySemanticOutputViewportChanged(preserveDuringCallbackSuppression);
	return true;
}

void WorldView::notifySemanticOutputViewportChanged(const bool preserveDuringCallbackSuppression)
{
	QScopedValueRollback forcePresentation(m_forceOutputPresentation, true);
	requestSemanticOutputRepaint(SemanticOutputRepaint::PresentationVisible,
	                             preserveDuringCallbackSuppression);
}

void WorldView::syncOutputScrollbackReviewState(const bool notifyReviewTarget,
                                                const bool forceReviewTargetNotify)
{
	setScrollbackSplitActive(!isAtBufferEnd());
	if (m_scrollbackSplitActive && notifyReviewTarget)
		updateAccessibleOutputReviewCursor(forceReviewTargetNotify);
}

int WorldView::outputScrollUnitsPerLine() const
{
	const WrapTextBrowser *const view = m_output ? m_output : m_liveOutput;
	if (!view)
		return 1;
	return qMax(1, qRound(nativeRowAdvance(view->font(), m_lineSpacing).pixels()));
}

int WorldView::nativeSplitTopScrollSeamValue(const int fullMaximum) const
{
	if (!m_scrollbackSplitActive || !m_liveOutput)
		return fullMaximum;

	const QRect liveTextRect = nativeOutputPaneRect(m_liveOutput);
	if (liveTextRect.isEmpty())
		return fullMaximum;
	return qMax(0, fullMaximum - liveTextRect.height());
}

void WorldView::syncOutputScrollSingleStep() const
{
	static_cast<void>(nativeOutputScrollState(m_output));
	static_cast<void>(nativeOutputScrollState(m_liveOutput));
	const int singleStep = outputScrollUnitsPerLine();
	if (m_nativePrimaryScrollState.valid)
		m_nativePrimaryScrollState.singleStep = singleStep;
	if (m_nativeLiveScrollState.valid)
		m_nativeLiveScrollState.singleStep = singleStep;
	if (!m_outputPresentationExposed)
		return;
	if (m_output)
	{
		if (QScrollBar *const bar = m_output->verticalScrollBar())
			bar->setSingleStep(singleStep);
	}
	if (m_liveOutput)
	{
		if (QScrollBar *const bar = m_liveOutput->verticalScrollBar())
			bar->setSingleStep(singleStep);
	}
	if (m_outputScrollBar)
		m_outputScrollBar->setSingleStep(singleStep);
}

void WorldView::synchronizeNativeOutputLayoutForPresentationChange() const
{
	if (!m_output || !m_nativeOutputCanvas)
		return;
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	syncNativeOutputScrollBarsFromLayout(lines, true);
	requestNativeOutputRepaint();
}

WorldView::NativeOutputScrollState *
WorldView::nativeOutputScrollStateForView(const WrapTextBrowser *view) const
{
	if (view == m_output)
		return &m_nativePrimaryScrollState;
	if (view == m_liveOutput)
		return &m_nativeLiveScrollState;
	return nullptr;
}

WorldView::NativeOutputScrollState WorldView::nativeOutputScrollState(const WrapTextBrowser *view) const
{
	NativeOutputScrollState *const state = nativeOutputScrollStateForView(view);
	if (!state)
		return {};
	if (!state->valid && view)
	{
		if (const QScrollBar *const bar = view->verticalScrollBar())
		{
			state->minimum    = bar->minimum();
			state->maximum    = bar->maximum();
			state->pageStep   = qMax(1, bar->pageStep());
			state->singleStep = qMax(1, bar->singleStep());
			state->value      = qBound(state->minimum, bar->value(), state->maximum);
			state->valid      = true;
		}
	}
	return *state;
}

void WorldView::applyNativeOutputScrollPresentation() const
{
	if (!m_outputPresentationExposed)
		return;
	auto applyPane = [this](const WrapTextBrowser *view)
	{
		if (!view)
			return;
		QScrollBar *const              bar   = view->verticalScrollBar();
		NativeOutputScrollState *const state = nativeOutputScrollStateForView(view);
		if (!bar || !state || !state->valid)
			return;
		QSignalBlocker blocker(bar);
		bar->setSingleStep(state->singleStep);
		bar->setPageStep(state->pageStep);
		bar->setRange(state->minimum, state->maximum);
		bar->setValue(state->value);
	};
	applyPane(m_output);
	applyPane(m_liveOutput);
	if (m_outputScrollBar && m_nativePrimaryScrollState.valid)
	{
		QSignalBlocker blocker(m_outputScrollBar);
		m_outputScrollBar->setSingleStep(m_nativePrimaryScrollState.singleStep);
		m_outputScrollBar->setPageStep(m_nativePrimaryScrollState.pageStep);
		m_outputScrollBar->setRange(m_nativePrimaryScrollState.minimum, m_nativePrimaryScrollState.maximum);
		m_outputScrollBar->setValue(m_nativePrimaryScrollState.value);
	}
}

void WorldView::syncNativeOutputScrollBarsFromLayout(const NativeOutputRenderLines &lines,
                                                     const bool                     allowLayoutBuild) const
{
	if (!m_output || !m_nativeOutputCanvas)
		return;

	struct ScrollPane
	{
			QRect            textRect;
			WrapTextBrowser *view{nullptr};
	};

	QVector<ScrollPane> panes;
	panes.reserve(2);

	QRect primaryTextRect = nativeOutputPaneRect(m_output);
	if (primaryTextRect.isEmpty())
		primaryTextRect = outputTextRectangle();
	if (!primaryTextRect.isEmpty())
		panes.push_back({primaryTextRect, m_output});

	if (m_scrollbackSplitActive && m_liveOutput)
	{
		const QRect liveTextRect = nativeOutputPaneRect(m_liveOutput);
		if (!liveTextRect.isEmpty())
			panes.push_back({liveTextRect, m_liveOutput});
	}

	if (panes.isEmpty())
		return;

	const bool wrapEnabled     = m_output->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int  wrapWidthPixels = nativeWrapWidthPixels(panes.constFirst().textRect.width(), wrapEnabled);
	const int  localWrapWidthPixels =
	    nativeLocalWrapWidthPixels(panes.constFirst().textRect.width(), wrapEnabled);
	const int   lineSpacingSetting  = qMax(0, m_lineSpacing);
	const QFont layoutFont          = m_output->font();
	const qreal fallbackLineAdvance = nativeRowAdvance(layoutFont, lineSpacingSetting).pixels();

	if (!lines.isEmpty() && !nativeLayoutCacheReadyFor(lines, wrapWidthPixels, localWrapWidthPixels,
	                                                   lineSpacingSetting, layoutFont))
	{
		if (!allowLayoutBuild)
			return;
		ensureNativeLayoutCaches(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
		                         layoutFont);
	}
	if (allowLayoutBuild)
	{
		prepareNativePrimaryViewportAnchorLayout(lines, wrapWidthPixels, localWrapWidthPixels,
		                                         lineSpacingSetting, layoutFont);
	}

	const qreal effectiveLineAdvance = (lines.isEmpty() || m_nativeLayoutCachedRowAdvance.pixels() <= 0.0)
	                                       ? fallbackLineAdvance
	                                       : m_nativeLayoutCachedRowAdvance.pixels();
	const qreal docY                 = (lines.isEmpty() || m_nativeLayoutHeightIndex.size() != lines.size())
	                                       ? 0.0
	                                       : m_nativeLayoutHeightIndex.totalHeight();
	const int   contentHeight        = qMax(0, static_cast<int>(std::ceil(docY)));
	const int   lineStep             = qMax(1, static_cast<int>(std::round(effectiveLineAdvance)));

	{
		QScopedValueRollback<bool> scrollSyncGuard(m_nativeScrollSyncInPaint, true);
		for (const ScrollPane &pane : panes)
		{
			if (!pane.view)
				continue;
			QScrollBar *const              bar          = pane.view->verticalScrollBar();
			NativeOutputScrollState *const logicalState = nativeOutputScrollStateForView(pane.view);
			if (!bar || !logicalState)
				continue;
			const NativeOutputScrollState previousState = nativeOutputScrollState(pane.view);

			const int                     pageStep  = qMax(1, pane.textRect.height());
			const int                     maxScroll = qMax(0, contentHeight - pageStep);
			const int                     oldValue  = previousState.value;
			const int                     oldMax    = previousState.maximum;
			const bool                    wasAtEnd  = oldValue >= oldMax;
			const bool canAutoFollowTail            = !(m_scrollbackSplitActive && pane.view == m_output);
			const int  splitTopSeamValue =
			    canAutoFollowTail ? maxScroll : nativeSplitTopScrollSeamValue(maxScroll);

			int targetValue = qBound(0, oldValue, maxScroll);
			if (wasAtEnd && !m_frozen && canAutoFollowTail)
				targetValue = maxScroll;
			bool primaryAnchorApplied = false;
			if (pane.view == m_output && m_nativePrimaryViewportAnchor.valid)
			{
				const bool canRestoreViewport = m_nativePrimaryViewportAnchor.revision ==
				                                    m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
				                                oldValue == m_nativePrimaryViewportAnchor.sourceScroll &&
				                                m_nativeLayoutSlots.size() == lines.size() &&
				                                m_nativeLayoutHeightIndex.size() == lines.size();
				if (!canRestoreViewport)
				{
					clearNativePrimaryViewportAnchor();
				}
				else if (m_nativePrimaryViewportAnchor.layoutPrepared)
				{
					const int anchorLine = resolveNativePrimaryViewportAnchorIndex(lines);
					if (anchorLine >= 0)
					{
						const qreal anchoredScroll = nativeLayoutCumulativeHeightAt(anchorLine) -
						                             m_nativePrimaryViewportAnchor.viewportTop;
						targetValue = qBound(0, static_cast<int>(std::round(anchoredScroll)), maxScroll);
						primaryAnchorApplied = true;
						if (m_nativeSplitTopHeadTrimPixelsRevision ==
						        m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
						    m_nativeSplitTopHeadTrimPixels > 0)
						{
							m_nativeSplitTopHeadTrimAdjustedRevision =
							    m_nativeRenderModel->m_nativeRenderLineCacheRevision;
						}
					}
					clearNativePrimaryViewportAnchor();
				}
			}
			if (!primaryAnchorApplied && !canAutoFollowTail &&
			    m_nativeSplitTopHeadTrimAdjustedRevision !=
			        m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
			    m_nativeSplitTopHeadTrimPixelsRevision ==
			        m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
			    m_nativeSplitTopHeadTrimPixels > 0)
			{
				const int trimmedScroll = qMax(0, m_nativeSplitTopHeadTrimPixels);
				targetValue             = qMax(0, targetValue - trimmedScroll);
				m_nativeSplitTopHeadTrimAdjustedRevision =
				    m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			}

			if (!canAutoFollowTail)
				targetValue = qMin(targetValue, splitTopSeamValue);

			const bool logicalValueChanged = previousState.valid && previousState.value != targetValue;
			logicalState->minimum          = 0;
			logicalState->maximum          = maxScroll;
			logicalState->pageStep         = pageStep;
			logicalState->singleStep       = lineStep;
			logicalState->value            = targetValue;
			logicalState->valid            = true;
			if (m_outputPresentationExposed)
			{
				const bool needsSingleStepUpdate = bar->singleStep() != lineStep;
				const bool needsPageStepUpdate   = bar->pageStep() != pageStep;
				const bool needsRangeUpdate      = bar->minimum() != 0 || bar->maximum() != maxScroll;
				const bool needsValueUpdate      = bar->value() != targetValue;
				if (needsSingleStepUpdate || needsPageStepUpdate || needsRangeUpdate || needsValueUpdate)
				{
					const bool updatesEnabled = bar->updatesEnabled();
					if (updatesEnabled)
						bar->setUpdatesEnabled(false);
					if (needsSingleStepUpdate)
						bar->setSingleStep(lineStep);
					if (needsPageStepUpdate)
						bar->setPageStep(pageStep);
					if (needsRangeUpdate)
						bar->setRange(0, maxScroll);
					if (needsValueUpdate)
						bar->setValue(targetValue);
					if (updatesEnabled)
						bar->setUpdatesEnabled(true);
				}
			}
			else if (logicalValueChanged && pane.view == m_output)
			{
				emit const_cast<WorldView *>(this)->outputScrollChanged();
			}
			if (pane.view == m_output && m_nativePrimaryViewportAnchor.valid &&
			    !m_nativePrimaryViewportAnchor.layoutPrepared)
			{
				m_nativePrimaryViewportAnchor.sourceScroll = targetValue;
			}
			if (!canAutoFollowTail && m_outputPresentationExposed)
			{
				refreshNativeOutputPanePaintStateFromLayout(pane.view, pane.textRect, targetValue, maxScroll,
				                                            lines);
			}
		}

		if (m_outputPresentationExposed && m_outputScrollBar)
		{
			if (m_nativePrimaryScrollState.valid)
			{
				QSignalBlocker externalBlock(m_outputScrollBar);
				m_outputScrollBar->setRange(m_nativePrimaryScrollState.minimum,
				                            m_nativePrimaryScrollState.maximum);
				m_outputScrollBar->setPageStep(m_nativePrimaryScrollState.pageStep);
				m_outputScrollBar->setSingleStep(m_nativePrimaryScrollState.singleStep);
				m_outputScrollBar->setValue(m_nativePrimaryScrollState.value);
			}
		}
	}
}

void WorldView::requestNativeOutputRepaint() const
{
	if (m_outputProjectionActive)
		return;
	requestNativeOutputRepaint({});
}

void WorldView::requestNativeOutputRepaint(const QRect &rect) const
{
	if (m_outputProjectionActive)
		return;
	if (!m_nativeOutputCanvas)
		return;
	if (m_runtime)
		m_runtime->recordIncomingPresentationRequests(false, true, false);
	if (!m_outputPresentationExposed)
	{
		m_outputPresentationRepaintDeferred = true;
		clearNativeOutputScrollBlitState();
		return;
	}
	if (rect.isValid())
	{
		requestNativeOutputRepaintRegion(QRegion(rect));
		return;
	}
	clearNativeOutputScrollBlitState();
	if (!m_nativeOutputRepaintQueued)
	{
		m_nativeOutputRepaintQueued = true;
		QMetaObject::invokeMethod(
		    const_cast<WorldView *>(this), [this] { flushQueuedNativeOutputRepaint(); },
		    Qt::QueuedConnection);
	}
	m_nativeOutputRepaintAll    = true;
	m_nativeOutputRepaintRegion = {};
}

void WorldView::requestNativeOutputRepaintRegion(const QRegion &region) const
{
	if (m_outputProjectionActive)
		return;
	if (!m_nativeOutputCanvas || region.isEmpty())
		return;
	if (m_runtime)
		m_runtime->recordIncomingPresentationRequests(false, true, false);
	if (!m_outputPresentationExposed)
	{
		m_outputPresentationRepaintDeferred = true;
		clearNativeOutputScrollBlitState();
		return;
	}
	if (m_nativeOutputRepaintAll)
		return;
	m_nativeOutputRepaintRegion += region;
	if (!m_nativeOutputRepaintQueued)
	{
		m_nativeOutputRepaintQueued = true;
		QMetaObject::invokeMethod(
		    const_cast<WorldView *>(this), [this] { flushQueuedNativeOutputRepaint(); },
		    Qt::QueuedConnection);
	}
}

void WorldView::flushQueuedNativeOutputRepaint() const
{
	if (!m_nativeOutputCanvas || !m_outputPresentationExposed)
	{
		m_nativeOutputRepaintQueued = false;
		m_nativeOutputRepaintAll    = false;
		m_nativeOutputRepaintRegion = {};
		if (!m_outputPresentationExposed)
		{
			m_outputPresentationRepaintDeferred = true;
			clearNativeOutputScrollBlitState();
		}
		return;
	}
	prepareNativeOutputPaintPlan();
	// Scroll geometry must also advance when occlusion or queued widget paints defer text drawing.
	syncNativeOutputScrollBarsFromLayout(nativeOutputRenderLines(), true);
	const bool    repaintAll    = std::exchange(m_nativeOutputRepaintAll, false);
	const QRegion requested     = std::exchange(m_nativeOutputRepaintRegion, {});
	m_nativeOutputRepaintQueued = false;
	const QRegion eligible =
	    m_nativeOutputPaintPlan.baseVisible.united(m_pendingMiniWindowOverlayDirtyRegion);
	const QRegion damage = repaintAll ? eligible : requested.intersected(eligible);
	m_pendingMiniWindowUnderlayDirtyRegion &= m_nativeOutputPaintPlan.baseVisible;
	if (!damage.isEmpty())
		m_nativeOutputCanvas->update(damage);
}

void WorldView::requestNativeOutputTailRepaint() const
{
	if (m_outputProjectionActive)
		return;
	if (!m_nativeOutputCanvas)
		return;

	const int tailBandHeight = qMax(16, outputScrollUnitsPerLine() * 4);
	QRect     repaintRect;
	auto      appendTailBand = [&repaintRect, tailBandHeight](const QRect &paneRect)
	{
		if (paneRect.isEmpty())
			return;
		const int   bandHeight = qMin(tailBandHeight, paneRect.height());
		const int   top        = qMax(paneRect.top(), paneRect.bottom() - bandHeight + 1);
		const QRect bandRect(paneRect.left(), top, paneRect.width(), bandHeight);
		repaintRect = repaintRect.isNull() ? bandRect : repaintRect.united(bandRect);
	};

	appendTailBand(nativeOutputPaneRect(m_output));
	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
		appendTailBand(nativeOutputPaneRect(m_liveOutput));

	if (repaintRect.isValid())
		requestNativeOutputRepaint(repaintRect);
	else
		requestNativeOutputRepaint();
}

bool WorldView::nativeOutputDeltaRepaintRect(const NativeOutputRenderLines &lines, QRect &repaintRect) const
{
	repaintRect = {};
	if (!m_nativeOutputCanvas || !m_output || lines.isEmpty())
		return false;
	if (m_nativeRenderModel->m_nativeRenderCacheDelta.revision !=
	        m_nativeRenderModel->m_nativeRenderLineCacheRevision ||
	    m_nativeRenderModel->m_nativeRenderCacheDelta.newLineCount != sizeToInt(lines.size()))
	{
		return false;
	}
	if (!m_nativeLayoutCacheValid ||
	    m_nativeLayoutCachedRenderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
	{
		return false;
	}
	if (m_nativeLayoutHeightIndex.size() != lines.size())
		return false;

	int       firstDirtyLine = -1;
	const int lineCount      = sizeToInt(lines.size());
	switch (m_nativeRenderModel->m_nativeRenderCacheDelta.kind)
	{
	case NativeRenderCacheDeltaKind::TailAppend:
	case NativeRenderCacheDeltaKind::TailRemove:
	{
		const int oldLineCount =
		    qBound(0, m_nativeRenderModel->m_nativeRenderCacheDelta.oldLineCount, lineCount);
		firstDirtyLine =
		    m_nativeRenderModel->m_nativeRenderCacheDelta.headLineMutated
		        ? 0
		        : qMax(0, oldLineCount -
		                      (m_nativeRenderModel->m_nativeRenderCacheDelta.tailLineMutated ? 1 : 0));
		break;
	}
	case NativeRenderCacheDeltaKind::HeadTrimTailAppend:
	case NativeRenderCacheDeltaKind::RuntimeLineRestitch:
	case NativeRenderCacheDeltaKind::RuntimeRangeRestitch:
		firstDirtyLine =
		    qBound(0, m_nativeRenderModel->m_nativeRenderCacheDelta.stablePrefixCount, lineCount - 1);
		break;
	case NativeRenderCacheDeltaKind::HeadMutation:
	case NativeRenderCacheDeltaKind::FullReset:
	case NativeRenderCacheDeltaKind::Unknown:
		return false;
	}
	if (firstDirtyLine < 0 || firstDirtyLine >= lineCount)
		return false;

	const qreal documentHeight      = m_nativeLayoutHeightIndex.totalHeight();
	auto        appendPaneDirtyRect = [&](const WrapTextBrowser *view)
	{
		if (!view || !view->isVisible())
			return;
		QRect paneRect = nativeOutputPaneRect(view);
		if (paneRect.isEmpty())
			return;

		const int nativeMaxScroll = qMax(0, static_cast<int>(std::ceil(documentHeight)) - paneRect.height());
		const int scrollY =
		    view->verticalScrollBar() ? qBound(0, view->verticalScrollBar()->value(), nativeMaxScroll) : 0;
		const bool  dirtyTopExact = firstDirtyLine <= m_nativeLayoutExactPrefixCount;
		const qreal dirtyTop      = dirtyTopExact ? static_cast<qreal>(paneRect.top()) +
		                                                nativeLayoutCumulativeHeightAt(firstDirtyLine) -
		                                                static_cast<qreal>(scrollY)
		                                          : static_cast<qreal>(paneRect.top());
		const auto  paneTop       = static_cast<qreal>(paneRect.top());
		const auto  paneBottom    = static_cast<qreal>(paneRect.bottom() + 1);
		if (dirtyTopExact && dirtyTop >= paneBottom)
			return;
		const qreal dirtyBottom = paneBottom;
		const int dirtyY = dirtyTop <= paneTop ? paneRect.top() : static_cast<int>(std::floor(dirtyTop)) - 2;
		const int dirtyHeight = qMax(1, static_cast<int>(std::ceil(dirtyBottom)) - dirtyY + 3);
		const QRect paneDirtyRect =
		    QRect(paneRect.left(), dirtyY, paneRect.width(), dirtyHeight).intersected(paneRect);
		if (!paneDirtyRect.isEmpty())
			repaintRect = repaintRect.isNull() ? paneDirtyRect : repaintRect.united(paneDirtyRect);
	};

	appendPaneDirtyRect(m_output);
	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
		appendPaneDirtyRect(m_liveOutput);
	return true;
}

QRect WorldView::nativeOutputVisiblePaneRepaintRect() const
{
	QRect repaintRect;
	auto  appendPaneRect = [this, &repaintRect](const WrapTextBrowser *view)
	{
		if (!view || !view->isVisible())
			return;
		const QRect paneRect = nativeOutputPaneRect(view);
		if (!paneRect.isEmpty())
			repaintRect = repaintRect.isNull() ? paneRect : repaintRect.united(paneRect);
	};

	appendPaneRect(m_output);
	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
		appendPaneRect(m_liveOutput);
	return repaintRect;
}

bool WorldView::requestNativeOutputScrollAwarePresentationRepaint(
    const WorldView::NativeOutputRenderLines &lines) const
{
	if (m_outputProjectionActive || !m_outputPresentationExposed || !m_nativeOutputCanvas || !m_output ||
	    !m_output->isVisible() || lines.isEmpty())
		return false;
	prepareNativeOutputPaintPlan();
	const NativeOutputPaintPlan &plan = m_nativeOutputPaintPlan;
	if (!plan.valid || m_wrapMarginUpdateQueued)
		return false;
	QRegion outputPanes(nativeOutputPaneRect(m_output));
	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
		outputPanes += nativeOutputPaneRect(m_liveOutput);
	if (!outputPanes.isEmpty() && plan.foregroundOpaque.boundingRect().contains(outputPanes.boundingRect()) &&
	    outputPanes.subtracted(plan.foregroundOpaque).isEmpty() && !m_nativeOutputRepaintAll &&
	    m_nativeOutputRepaintRegion.intersected(outputPanes).isEmpty() &&
	    m_pendingMiniWindowOverlayDirtyRegion.intersected(outputPanes).isEmpty())
	{
		clearNativeOutputScrollBlitState();
		return true;
	}
	const NativeOutputScrollChanges &changes = m_nativeOutputScrollChanges;
	if (m_scrollbackSplitActive || m_nativeOutputRepaintAll)
		return false;
	if (m_fadeEnabled && !m_frozen)
		return false;
	if (changes.revision != m_nativeRenderModel->m_nativeRenderLineCacheRevision ||
	    changes.lineCount != sizeToInt(lines.size()))
	{
		return false;
	}
	const NativeOutputPanePaintState &sourceState =
	    m_nativeOutputScrollBlitPending ? m_nativeOutputScrollBlitTargetState : m_nativePrimaryPaintState;
	if (m_nativeRenderModel->m_nativeRenderLineCacheRevision == 0 || !sourceState.valid ||
	    sourceState.renderRevision != changes.fromRevision)
	{
		return false;
	}

	int selectionStartLine   = 0;
	int selectionStartColumn = 0;
	int selectionEndLine     = 0;
	int selectionEndColumn   = 0;
	if (nativeOutputSelectionBounds(selectionStartLine, selectionStartColumn, selectionEndLine,
	                                selectionEndColumn))
	{
		return false;
	}

	const QRect paneRect = nativeOutputPaneRect(m_output);
	if (paneRect.isEmpty() || sourceState.paneRect != paneRect)
	{
		return false;
	}
	const QScrollBar *const scrollBar = m_output->verticalScrollBar();
	const int currentScrollY   = scrollBar ? qMax(0, scrollBar->value()) : qMax(0, outputScrollPosition());
	const int currentScrollMax = scrollBar ? qMax(0, scrollBar->maximum()) : 0;
	if (currentScrollY < currentScrollMax || sourceState.scrollY < sourceState.scrollMax)
		return false;

	if (sourceState.visibleLineKeys.isEmpty() ||
	    sourceState.visibleLineKeys.size() != sourceState.visibleLineTops.size() ||
	    sourceState.visibleLineKeys.size() != sourceState.visibleLineBottoms.size() ||
	    sourceState.visibleLineKeys.size() != sourceState.visibleLinePaintHashes.size() ||
	    sourceState.visibleLineKeys.size() != sourceState.visibleFirstRuntimeLineNumbers.size() ||
	    sourceState.visibleLineKeys.size() != sourceState.visibleLastRuntimeLineNumbers.size())
	{
		return false;
	}

	const bool  wrapEnabled          = m_output->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int   wrapWidthPixels      = nativeWrapWidthPixels(paneRect.width(), wrapEnabled);
	const int   localWrapWidthPixels = nativeLocalWrapWidthPixels(paneRect.width(), wrapEnabled);
	const int   lineSpacingSetting   = qMax(0, m_lineSpacing);
	const QFont layoutFont           = m_output->font();
	if (!nativeLayoutCacheReadyFor(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
	                               layoutFont) ||
	    m_nativeLayoutHeightIndex.size() != lines.size() || m_nativeLayoutSlots.size() != lines.size())
	{
		return false;
	}

	const auto visibleLineRangeForScroll =
	    [this, &lines](const int scrollY, const int paneHeight, int &firstLine, int &lastLine)
	{
		const auto visibleTop    = static_cast<qreal>(scrollY);
		const auto visibleBottom = static_cast<qreal>(scrollY + paneHeight - 1);
		firstLine                = nativeLayoutLineAtY(visibleTop);
		lastLine                 = qMin(sizeToInt(lines.size()) - 1, nativeLayoutLineAtY(visibleBottom));
		return firstLine <= lastLine;
	};

	int currentFirstVisibleLine = 0;
	int currentLastVisibleLine  = 0;
	if (!visibleLineRangeForScroll(currentScrollY, paneRect.height(), currentFirstVisibleLine,
	                               currentLastVisibleLine))
	{
		return false;
	}
	if (ensureNativeLayoutRange(lines, qMax(0, currentFirstVisibleLine - 2),
	                            qMin(sizeToInt(lines.size()) - 1, currentLastVisibleLine + 2),
	                            wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting, layoutFont))
	{
		if (!visibleLineRangeForScroll(currentScrollY, paneRect.height(), currentFirstVisibleLine,
		                               currentLastVisibleLine))
		{
			return false;
		}
	}

	NativeOutputPanePaintState targetState;
	if (!captureNativeOutputPanePaintState(targetState, paneRect, currentScrollY, currentScrollMax, lines))
		return false;
	QRect     dirtyRect;
	const int firstDirtyLine = changes.firstDirtyLine;
	if (firstDirtyLine < sizeToInt(lines.size()) && firstDirtyLine <= currentLastVisibleLine)
	{
		const qreal dirtyTop = static_cast<qreal>(paneRect.top()) +
		                       nativeLayoutCumulativeHeightAt(firstDirtyLine) -
		                       static_cast<qreal>(currentScrollY);
		const int   dirtyY =
		    dirtyTop <= paneRect.top() ? paneRect.top() : static_cast<int>(std::floor(dirtyTop)) - 2;
		dirtyRect = QRect(paneRect.left(), dirtyY, paneRect.width(), paneRect.bottom() - dirtyY + 1)
		                .intersected(paneRect);
	}
	QHash<quint64, int> currentLineIndexesByKey;
	currentLineIndexesByKey.reserve(targetState.visibleLineKeys.size());
	for (int currentIndex = 0; currentIndex < targetState.visibleLineKeys.size(); ++currentIndex)
	{
		const int lineIndex = targetState.visibleLineIndexes.at(currentIndex);
		if (lineIndex < 0 || lineIndex >= m_nativeLayoutSlots.size() ||
		    m_nativeLayoutSlots.at(lineIndex).rowsExact == 0)
			return false;
		const quint64 lineKey = targetState.visibleLineKeys.at(currentIndex);
		if (lineKey == 0 || currentLineIndexesByKey.contains(lineKey))
			return false;
		currentLineIndexesByKey.insert(lineKey, currentIndex);
	}

	bool shiftEstablished = false;
	int  pixelShift       = 0;
	for (int oldIndex = 0; oldIndex < sourceState.visibleLineKeys.size(); ++oldIndex)
	{
		const auto currentIndex = currentLineIndexesByKey.constFind(sourceState.visibleLineKeys.at(oldIndex));
		if (currentIndex == currentLineIndexesByKey.cend())
			continue;
		if (targetState.visibleLinePaintHashes.at(*currentIndex) !=
		        sourceState.visibleLinePaintHashes.at(oldIndex) ||
		    targetState.visibleFirstRuntimeLineNumbers.at(*currentIndex) !=
		        sourceState.visibleFirstRuntimeLineNumbers.at(oldIndex) ||
		    targetState.visibleLastRuntimeLineNumbers.at(*currentIndex) !=
		        sourceState.visibleLastRuntimeLineNumbers.at(oldIndex))
		{
			return false;
		}
		const int topShift =
		    targetState.visibleLineTops.at(*currentIndex) - sourceState.visibleLineTops.at(oldIndex);
		const int bottomShift =
		    targetState.visibleLineBottoms.at(*currentIndex) - sourceState.visibleLineBottoms.at(oldIndex);
		if (std::abs(topShift - bottomShift) > 1)
			return false;
		if (!shiftEstablished)
		{
			pixelShift       = topShift;
			shiftEstablished = true;
		}
		else if (std::abs(pixelShift - topShift) > 1 || std::abs(pixelShift - bottomShift) > 1)
		{
			return false;
		}
	}
	if (!shiftEstablished || pixelShift > 0 || -pixelShift >= paneRect.height())
		return false;

	int mappedVisibleLineCount = 0;
	for (int oldIndex = 0; oldIndex < sourceState.visibleLineKeys.size(); ++oldIndex)
	{
		const int shiftedTop    = sourceState.visibleLineTops.at(oldIndex) + pixelShift;
		const int shiftedBottom = sourceState.visibleLineBottoms.at(oldIndex) + pixelShift;
		if (shiftedBottom <= 0 || shiftedTop >= paneRect.height())
			continue;

		const auto currentIndex = currentLineIndexesByKey.constFind(sourceState.visibleLineKeys.at(oldIndex));
		if (currentIndex == currentLineIndexesByKey.cend() ||
		    targetState.visibleLinePaintHashes.at(*currentIndex) !=
		        sourceState.visibleLinePaintHashes.at(oldIndex) ||
		    targetState.visibleFirstRuntimeLineNumbers.at(*currentIndex) !=
		        sourceState.visibleFirstRuntimeLineNumbers.at(oldIndex) ||
		    targetState.visibleLastRuntimeLineNumbers.at(*currentIndex) !=
		        sourceState.visibleLastRuntimeLineNumbers.at(oldIndex) ||
		    std::abs(targetState.visibleLineTops.at(*currentIndex) - shiftedTop) > 1 ||
		    std::abs(targetState.visibleLineBottoms.at(*currentIndex) - shiftedBottom) > 1)
		{
			return false;
		}
		++mappedVisibleLineCount;
	}
	if (mappedVisibleLineCount <= 0)
		return false;

	const QRegion pendingDamage = m_nativeOutputRepaintRegion;
	const QRegion fixed   = (plan.stationaryForeground | plan.stationaryBackground | pendingDamage |
	                         m_pendingMiniWindowOverlayDirtyRegion | m_pendingMiniWindowUnderlayDirtyRegion |
	                         textRectangleCompatibilityRegionWithin(paneRect))
	                            .intersected(paneRect);
	const QRegion movable = QRegion(paneRect).subtracted(fixed);
	const QRegion protectedOpaque = plan.foregroundOpaque.subtracted(m_pendingMiniWindowOverlayDirtyRegion);
	const auto    transformDamage = [&](const QRegion &region)
	{
		QRegion transformed = region.intersected(fixed);
		for (const QRect &part : movable)
			transformed += region.intersected(part).translated(0, pixelShift).intersected(part);
		return transformed;
	};
	QRegion exposedRegion;
	QRegion repaintRegion;
	if (m_nativeOutputScrollBlitPending)
	{
		repaintRegion = transformDamage(m_nativeOutputScrollBlitRepaintRegion);
	}
	if (pixelShift < 0)
		for (const QRect &part : movable)
		{
			if (part.height() > -pixelShift)
				m_nativeOutputCanvas->scroll(0, pixelShift, part);
			const QRegion exposed = QRegion(part).subtracted(QRegion(part.translated(0, pixelShift)));
			exposedRegion += exposed;
		}
	repaintRegion += exposedRegion;
	repaintRegion += textRectangleCompatibilityRegionWithin(paneRect);
	if (dirtyRect.isValid())
		repaintRegion += dirtyRect;
	repaintRegion += fixed.subtracted(plan.foregroundOpaque);
	repaintRegion += pendingDamage.intersected(paneRect);
	repaintRegion = repaintRegion.subtracted(protectedOpaque).intersected(paneRect);
	if (repaintRegion.isEmpty())
	{
		clearNativeOutputScrollBlitState();
		m_nativePrimaryPaintState = std::move(targetState);
		return true;
	}

	m_nativeOutputScrollBlitPending       = true;
	m_nativeOutputScrollBlitTargetState   = std::move(targetState);
	m_nativeOutputScrollBlitRepaintRegion = repaintRegion;
	m_nativeOutputScrollChanges           = {};
	// This presentation is already coalesced. Submit its damage alongside QWidget::scroll's update,
	// so Qt can combine both before painting rather than painting again after another queued callback.
	m_nativeOutputRepaintRegion = {};
	m_nativeOutputCanvas->update(repaintRegion.united(pendingDamage.subtracted(paneRect)));
	return true;
}

void WorldView::requestNativeOutputPresentationRepaint(const bool repaintVisiblePanes) const
{
	requestNativeOutputPresentationRepaint(repaintVisiblePanes, nativeOutputRenderLines());
}

void WorldView::requestNativeOutputPresentationRepaint(const bool repaintVisiblePanes,
                                                       const WorldView::NativeOutputRenderLines &lines) const
{
	if (repaintVisiblePanes)
	{
		if (requestNativeOutputScrollAwarePresentationRepaint(lines))
			return;
		clearNativeOutputScrollBlitState();

		const QRect repaintRect = nativeOutputVisiblePaneRepaintRect();
		if (repaintRect.isValid())
			requestNativeOutputRepaint(repaintRect);
		else
			requestNativeOutputRepaint();
		return;
	}

	QRect repaintRect;
	if (nativeOutputDeltaRepaintRect(lines, repaintRect))
	{
		if (repaintRect.isValid())
			requestNativeOutputRepaint(repaintRect);
		return;
	}
	requestNativeOutputRepaint();
}

void WorldView::resetAccessibleOutputStateForRenderModelChange() const
{
	m_accessibleOutputCharacterCount = -1;
	m_accessibleOutputRevision       = 0;
	m_accessibleOutputLineIndex.clear();
	m_accessibleOutputLineIndexRevision = 0;
	m_accessibleOutputLineIndexValid    = false;
	m_accessibleOutputPendingTextEdits.clear();
	m_accessibleOutputPendingTailAppend              = false;
	m_accessibleOutputLastAnnouncedPartialText       = QString();
	m_accessibleOutputLiveEventsSuppressed           = false;
	m_accessibleOutputReviewActive                   = false;
	m_accessibleOutputReviewTargetKind               = AccessibleOutputReviewTargetKind::None;
	m_accessibleOutputReviewLastNotifiedCursorOffset = -1;
	m_accessibleOutputReviewLastNotifiedScrollValue  = -1;
	m_outputKeyboardReview.reset();
}

void WorldView::ensureAccessibleOutputLineIndex(const NativeOutputRenderLines &lines) const
{
	if (m_accessibleOutputLineIndexValid &&
	    m_accessibleOutputLineIndexRevision == m_nativeRenderModel->m_nativeRenderLineCacheRevision)
		return;
	QVector<int> lengths;
	lengths.reserve(lines.size());
	for (const NativeOutputRenderLine &line : lines)
		lengths.push_back(sizeToInt(line.text.size()));
	m_accessibleOutputLineIndex.reset(lengths);
	m_accessibleOutputLineIndexRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	m_accessibleOutputLineIndexValid    = true;
}

QString WorldView::accessibleOutputText(const NativeOutputRenderLines &lines, const int startOffset,
                                        const int endOffset) const
{
	ensureAccessibleOutputLineIndex(lines);
	return m_accessibleOutputLineIndex.text(
	    startOffset, endOffset, [&lines](const int line) -> const QString & { return lines.at(line).text; });
}

void WorldView::primeAccessibleOutputTextState() const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	ensureAccessibleOutputLineIndex(lines);
	m_accessibleOutputCharacterCount = m_accessibleOutputLineIndex.characterCount();
	m_accessibleOutputRevision       = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	m_accessibleOutputPendingTextEdits.clear();
}

void WorldView::consumeAccessibleOutputTextDelta(const NativeRenderCacheDelta &delta) const
{
	if (!QAccessible::isActive())
	{
		m_accessibleOutputLineIndexValid = false;
		m_accessibleOutputPendingTextEdits.clear();
		return;
	}
	if (!m_accessibleOutputLineIndexValid || m_accessibleOutputLineIndexRevision != delta.fromRevision)
	{
		m_accessibleOutputLineIndexValid = false;
		m_accessibleOutputPendingTextEdits.clear();
		return;
	}

	const bool emitTextEvents = !m_runtimeObserver &&
	                            !(m_runtime && m_runtime->hasMushReaderLiveSpeechOwner()) &&
	                            qtAccessibilityOutputSpeechEnabled();
	auto       eventText = [](const QVector<QString> &textLines, const int firstLine, const int totalLines)
	{
		if (textLines.isEmpty())
			return QString();
		QStringList joinedLines;
		joinedLines.reserve(textLines.size());
		for (const QString &line : textLines)
			joinedLines.push_back(line);
		QString text = joinedLines.join(QLatin1Char('\n'));
		if (firstLine > 0)
			text.prepend(QLatin1Char('\n'));
		else if (textLines.size() < totalLines)
			text.append(QLatin1Char('\n'));
		return text;
	};
	for (const NativeRenderCacheDelta::TextEdit &edit : delta.textEdits)
	{
		const int oldLineCount = m_accessibleOutputLineIndex.lineCount();
		const int removeCount  = sizeToInt(edit.removedLines.size());
		const int insertCount  = sizeToInt(edit.insertedLines.size());
		if (edit.firstLine < 0 || edit.firstLine > oldLineCount ||
		    removeCount > oldLineCount - edit.firstLine)
		{
			m_accessibleOutputLineIndexValid = false;
			m_accessibleOutputPendingTextEdits.clear();
			return;
		}

		int position = 0;
		if (!m_runtimeObserver)
		{
			if (edit.firstLine == oldLineCount)
				position = m_accessibleOutputLineIndex.characterCount();
			else if (edit.firstLine > 0)
				position = qMax(0, m_accessibleOutputLineIndex.offsetForPosition({edit.firstLine, 0}) - 1);
		}
		const int     newLineCount = oldLineCount - removeCount + insertCount;
		const QString removedText =
		    m_runtimeObserver ? QString() : eventText(edit.removedLines, edit.firstLine, oldLineCount);
		const QString insertedText =
		    m_runtimeObserver ? QString() : eventText(edit.insertedLines, edit.firstLine, newLineCount);
		QVector<int> insertedLengths;
		insertedLengths.reserve(insertCount);
		for (const QString &line : edit.insertedLines)
			insertedLengths.push_back(sizeToInt(line.size()));
		if (!m_accessibleOutputLineIndex.replace(edit.firstLine, removeCount, insertedLengths))
		{
			m_accessibleOutputLineIndexValid = false;
			m_accessibleOutputPendingTextEdits.clear();
			return;
		}
		if (!m_runtimeObserver && removedText != insertedText)
		{
			const bool announce =
			    m_accessibleOutputPendingTailAppend && edit.firstLine + removeCount == oldLineCount;
			if (!m_accessibleOutputPendingTextEdits.isEmpty())
			{
				PendingAccessibleOutputTextEdit &last = m_accessibleOutputPendingTextEdits.last();
				if (last.position == position && last.insertedText.isEmpty() && removedText.isEmpty())
				{
					last.insertedText  = insertedText;
					last.emitTextEvent = last.emitTextEvent && emitTextEvents;
					last.announce      = last.announce || announce;
					if (last.removedText == last.insertedText)
						m_accessibleOutputPendingTextEdits.removeLast();
					continue;
				}
			}
			m_accessibleOutputPendingTextEdits.push_back(
			    {position, removedText, insertedText, emitTextEvents, announce});
		}
	}
	if (m_accessibleOutputLineIndex.lineCount() != delta.newLineCount)
	{
		m_accessibleOutputLineIndexValid = false;
		m_accessibleOutputPendingTextEdits.clear();
		return;
	}
	m_accessibleOutputLineIndexRevision = delta.revision;
}

void WorldView::notifyAccessibleOutputPresented(const NativeOutputRenderLines &lines) const
{
	const bool pendingTailAppend =
	    m_runtimeOutputMutationBatchDepth > 0 && m_accessibleOutputPendingTailAppend;
	const auto retainPendingAnnouncement = qScopeGuard(
	    [this, pendingTailAppend]
	    {
		    if (m_runtimeOutputMutationBatchDepth > 0 && pendingTailAppend)
			    m_accessibleOutputPendingTailAppend = true;
	    });
	auto clearTransientReview = [this]
	{
		if (m_accessibleOutputReviewTargetKind == AccessibleOutputReviewTargetKind::Transient &&
		    !m_scrollbackSplitActive)
		{
			clearAccessibleOutputReviewCursor();
		}
	};

	if (!QAccessible::isActive())
	{
		m_accessibleOutputCharacterCount = -1;
		m_accessibleOutputRevision       = 0;
		m_accessibleOutputLineIndex.clear();
		m_accessibleOutputLineIndexRevision = 0;
		m_accessibleOutputLineIndexValid    = false;
		m_accessibleOutputPendingTextEdits.clear();
		m_accessibleOutputPendingTailAppend        = false;
		m_accessibleOutputLastAnnouncedPartialText = QString();
		m_accessibleOutputLiveEventsSuppressed     = false;
		clearTransientReview();
		return;
	}
	ensureAccessibleOutputLineIndex(lines);

	const bool suppressLiveAccessibilityEvents = m_runtimeObserver ||
	                                             (m_runtime && m_runtime->hasMushReaderLiveSpeechOwner()) ||
	                                             !qtAccessibilityOutputSpeechEnabled();
	const bool revisionChanged =
	    m_accessibleOutputRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	if (suppressLiveAccessibilityEvents)
	{
		m_accessibleOutputCharacterCount = m_accessibleOutputLineIndex.characterCount();
		m_accessibleOutputRevision       = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		m_accessibleOutputPendingTextEdits.clear();
		m_accessibleOutputPendingTailAppend = false;
		m_accessibleOutputLastAnnouncedPartialText.clear();
		m_accessibleOutputLiveEventsSuppressed = true;
		clearTransientReview();
		return;
	}

	if (!m_accessibleOutputLiveEventsSuppressed && m_accessibleOutputCharacterCount >= 0 && !revisionChanged)
	{
		m_accessibleOutputPendingTailAppend = false;
		clearTransientReview();
		return;
	}

	const int  currentCharacterCount          = m_accessibleOutputLineIndex.characterCount();
	const bool wasLiveAccessibilitySuppressed = m_accessibleOutputLiveEventsSuppressed;
	m_accessibleOutputLiveEventsSuppressed    = false;
	if (m_accessibleOutputCharacterCount < 0)
	{
		m_accessibleOutputCharacterCount = currentCharacterCount;
		m_accessibleOutputRevision       = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		m_accessibleOutputPendingTextEdits.clear();
		clearTransientReview();
		return;
	}

	if (!revisionChanged || (wasLiveAccessibilitySuppressed && m_accessibleOutputPendingTextEdits.isEmpty()))
	{
		m_accessibleOutputCharacterCount = currentCharacterCount;
		m_accessibleOutputRevision       = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		m_accessibleOutputPendingTextEdits.clear();
		clearTransientReview();
		return;
	}

	auto announceCanvasText = [this](const QString &announcement) -> bool
	{
		if (!m_nativeOutputCanvas || !m_nativeOutputCanvas->isVisible() || announcement.isEmpty())
			return false;
		QAccessibleAnnouncementEvent event(m_nativeOutputCanvas, announcement);
		event.setPoliteness(QAccessible::AnnouncementPoliteness::Polite);
		QAccessible::updateAccessibility(&event);
		return true;
	};
	QStringList announcements;
	if (m_nativeOutputCanvas && m_nativeOutputCanvas->isVisible())
	{
		for (const PendingAccessibleOutputTextEdit &edit : std::as_const(m_accessibleOutputPendingTextEdits))
		{
			if (edit.emitTextEvent && edit.removedText.isEmpty())
			{
				QAccessibleTextInsertEvent event(m_nativeOutputCanvas, edit.position, edit.insertedText);
				QAccessible::updateAccessibility(&event);
			}
			else if (edit.emitTextEvent)
			{
				QAccessibleTextUpdateEvent event(m_nativeOutputCanvas, edit.position, edit.removedText,
				                                 edit.insertedText);
				QAccessible::updateAccessibility(&event);
			}
			if (!edit.announce && edit.removedText.isEmpty())
				continue;
			const QString announcement =
			    edit.removedText.isEmpty() ? trimLeadingAnnouncementBreaks(edit.insertedText)
				                           : accessibleAnnouncementDelta(edit.removedText, edit.insertedText);
			if (!announcement.isEmpty())
				announcements.push_back(announcement);
		}
	}
	const QString announcement = announcements.join(QLatin1Char('\n'));
	if (!announcement.isEmpty() && announcement == m_accessibleOutputLastAnnouncedPartialText)
		m_accessibleOutputLastAnnouncedPartialText.clear();
	else if (announceCanvasText(announcement))
	{
		const QString partialAnnouncement =
		    m_nativeRenderModel->m_nativePartialRenderLineApplied
		        ? trimLeadingAnnouncementBreaks(m_nativeRenderModel->m_nativePartialRenderLineText)
		        : QString();
		m_accessibleOutputLastAnnouncedPartialText =
		    !partialAnnouncement.isEmpty() && announcement == partialAnnouncement ? announcement : QString();
	}
	m_accessibleOutputCharacterCount = currentCharacterCount;
	m_accessibleOutputRevision       = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	m_accessibleOutputPendingTextEdits.clear();
	m_accessibleOutputPendingTailAppend = false;
	clearTransientReview();
}

WrapTextBrowser *WorldView::accessibleOutputTargetView() const
{
	if (m_scrollbackSplitActive && m_output)
		return m_output;
	return activeOutputView();
}

bool WorldView::qtAccessibilityOutputSpeechEnabled() const
{
	return !m_runtime || m_runtime->isQtAccessibilitySpeechEnabled();
}

WorldView::AccessibleOutputReviewSpeechTarget WorldView::accessibleOutputReviewSpeechTarget() const
{
	if (m_runtime && m_runtime->hasMushReaderLiveSpeechOwner())
	{
		return m_runtime->isMushReaderSpeechEnabled() ? AccessibleOutputReviewSpeechTarget::MushReader
		                                              : AccessibleOutputReviewSpeechTarget::None;
	}
	return qtAccessibilityOutputSpeechEnabled() ? AccessibleOutputReviewSpeechTarget::QtAccessibility
	                                            : AccessibleOutputReviewSpeechTarget::None;
}

bool WorldView::accessibleOutputCursorEventsEnabled() const
{
	return accessibleOutputCursorEventsEnabled(accessibleOutputReviewSpeechTarget());
}

bool WorldView::accessibleOutputCursorEventsEnabled(const AccessibleOutputReviewSpeechTarget speechTarget)
{
	return speechTarget != AccessibleOutputReviewSpeechTarget::None;
}

int WorldView::accessibleOutputCursorPosition() const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (m_outputKeyboardReview && !m_outputKeyboardReview->pendingFind &&
	    (m_accessibleOutputReviewTargetKind == AccessibleOutputReviewTargetKind::Transient ||
	     m_accessibleOutputReviewTargetKind == AccessibleOutputReviewTargetKind::SplitTopPane) &&
	    m_accessibleOutputReviewLastNotifiedCursorOffset >= 0 && accessibleOutputCursorEventsEnabled())
	{
		return qBound(0, m_accessibleOutputReviewLastNotifiedCursorOffset,
		              accessibleOutputCharacterCount(lines));
	}
	if (m_outputKeyboardReview && !m_outputKeyboardReview->pendingFind)
	{
		if (const NativeOutputPosition review = outputKeyboardReviewPosition(lines); review.line >= 0)
			return saturatedAccessibleAdd(accessibleOutputOffsetForLine(lines, review.line), review.column);
	}
	if (!accessibleOutputCursorEventsEnabled())
		return accessibleOutputCharacterCount(lines);
	if (m_accessibleOutputReviewActive && !lines.isEmpty())
	{
		int startLine   = 0;
		int startColumn = 0;
		int endLine     = 0;
		int endColumn   = 0;
		if (nativeOutputSelectionBounds(startLine, startColumn, endLine, endColumn))
		{
			const int lineIndex = qBound(0, startLine - 1, sizeToInt(lines.size()) - 1);
			return saturatedAccessibleAdd(accessibleOutputOffsetForLine(lines, lineIndex),
			                              qMax(0, startColumn - 1));
		}
		if (m_accessibleOutputReviewLastNotifiedCursorOffset >= 0)
		{
			return qBound(0, m_accessibleOutputReviewLastNotifiedCursorOffset,
			              accessibleOutputCharacterCount(lines));
		}
	}
	if (!m_accessibleOutputReviewActive || !m_scrollbackSplitActive)
		return accessibleOutputCharacterCount(lines);
	return accessibleOutputReviewCursorPositionForTopPane();
}

const WorldView *WorldView::outputKeyboardReviewOwnerForRenderUpdate() const
{
	if (m_outputProjectionActive)
		return nullptr;
	if (m_outputKeyboardReview)
		return this;
	const WorldView *const primary = m_runtimeObserver && m_runtime ? m_runtime->view() : nullptr;
	if (primary && primary->m_nativeRenderModel == m_nativeRenderModel && primary->m_outputKeyboardReview)
		return primary;
	return nullptr;
}

WorldView::NativeOutputSourceAnchor
WorldView::captureOutputKeyboardReviewSource(const NativeOutputRenderLines &lines,
                                             const NativeOutputPosition    &position) const
{
	NativeOutputSourceAnchor source =
	    captureNativeOutputSourceAnchor(lines, position, false, NativeOutputSourceAnchorGravity::Left);
	if (source.kind != NativeOutputSourceFragmentKind::PartialOutput)
		return source;
	if (m_nativeRenderModel->m_nativeHasPartialOutput &&
	    m_nativeRenderModel->m_nativePartialOutputRevision == source.partialRevision)
	{
		source.lineNumber = m_nativeRenderModel->m_nativePartialReservedLineNumber;
	}
	if (source.lineNumber == 0 && m_outputKeyboardReview &&
	    m_outputKeyboardReview->source.kind == NativeOutputSourceFragmentKind::PartialOutput &&
	    m_outputKeyboardReview->source.partialRevision == source.partialRevision)
	{
		source.lineNumber = m_outputKeyboardReview->source.lineNumber;
	}
	return source;
}

WorldView::OutputKeyboardReviewSourceLocation
WorldView::outputKeyboardReviewSourceLocation(const int                                        row,
                                              const WorldOutputRenderModel::RuntimeSourceSpan &span) const
{
	if (m_outputKeyboardReview->source.kind == NativeOutputSourceFragmentKind::RuntimeLinePrefix)
		return {row, span.prefixStart, span.prefixLength};
	return {row, span.textStart, span.textLength};
}

void WorldView::rebaseOutputKeyboardReviewSource(const NativeOutputRenderLines            &lines,
                                                 const OutputKeyboardReviewSourceLocation &location) const
{
	OutputKeyboardReview &review = *m_outputKeyboardReview;
	const auto text = QStringView(lines.at(location.row).text).mid(location.start, location.length);
	if (text.startsWith(review.source.fragmentSnapshot))
	{
		review.position = {location.row, location.start + review.source.fragmentOffset};
		if (text != review.source.fragmentSnapshot)
			review.source.fragmentSnapshot = text.toString();
	}
	else
	{
		review.position = {location.row, 0};
		review.source   = captureOutputKeyboardReviewSource(lines, review.position);
	}
	review.needsSourceResolution = false;
}

void WorldView::transformOutputKeyboardReview(const NativeRenderCacheDelta &delta) const
{
	if (!m_outputKeyboardReview)
		return;
	OutputKeyboardReview &review        = *m_outputKeyboardReview;
	const auto            rebuiltSource = std::exchange(review.rebuiltSource, {});
	if (rebuiltSource.row >= 0 && rebuiltSource.row < delta.newLineCount)
	{
		if (review.source.kind == NativeOutputSourceFragmentKind::PartialOutput)
		{
			review.source.kind            = NativeOutputSourceFragmentKind::RuntimeLine;
			review.source.partialRevision = 0;
		}
		rebaseOutputKeyboardReviewSource(m_nativeRenderModel->m_nativeRenderLineCache, rebuiltSource);
		return;
	}
	if (review.source.kind == NativeOutputSourceFragmentKind::PartialOutput)
	{
		review.needsSourceResolution |= delta.kind == NativeRenderCacheDeltaKind::TailRemove;
		return;
	}
	const bool trackTailMutation =
	    !delta.tailRuntimeSourcesUnchanged && delta.kind != NativeRenderCacheDeltaKind::RuntimeRangeRestitch;
	const NativeOutputEndpointDeltaTransform transformed =
	    transformNativeOutputEndpointForDelta(review.position, delta, trackTailMutation);
	review.needsSourceResolution |= transformed.sourceResolutionRequired;
}

WorldView::NativeOutputPosition
WorldView::outputKeyboardReviewPosition(const NativeOutputRenderLines &lines) const
{
	if (!m_outputKeyboardReview || m_outputProjectionActive)
		return {};

	OutputKeyboardReview &review   = *m_outputKeyboardReview;
	const int             lastLine = sizeToInt(lines.size()) - 1;
	if (review.needsSourceResolution)
	{
		if (review.source.kind != NativeOutputSourceFragmentKind::PartialOutput || lastLine < 0 ||
		    !m_nativeRenderModel->m_nativePartialRenderLineApplied ||
		    review.source.partialRevision != m_nativeRenderModel->m_nativePartialRenderLineSourceRevision)
		{
			m_outputKeyboardReview.reset();
			return {};
		}
		const int length = sizeToInt(m_nativeRenderModel->m_nativePartialRenderLineText.size());
		rebaseOutputKeyboardReviewSource(lines,
		                                 {lastLine, sizeToInt(lines.last().text.size()) - length, length});
	}
	return review.position;
}

void WorldView::moveOutputKeyboardReview(const OutputReviewAction action) const
{
	if (action == OutputReviewAction::Live)
	{
		if (m_outputKeyboardReview)
		{
			const int cursorBefore = !m_outputKeyboardReview->pendingFind && QAccessible::isActive()
			                             ? accessibleOutputCursorPosition()
			                             : -1;
			m_outputKeyboardReview.reset();
			if (cursorBefore >= 0)
			{
				const int cursorAfter = accessibleOutputCursorPosition();
				if (cursorBefore != cursorAfter)
					notifyAccessibleOutputCaretMoved(cursorAfter);
			}
		}
		return;
	}

	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty() || m_outputProjectionActive)
		return;
	const int            lastLine   = sizeToInt(lines.size()) - 1;
	NativeOutputPosition position   = outputKeyboardReviewPosition(lines);
	const bool           continuing = position.line >= 0;
	if (!continuing)
		position = {lastLine, sizeToInt(lines.at(lastLine).text.size())};

	using QMudAccessibleTextUtils::TextBoundaryQuery;
	using QMudAccessibleTextUtils::TextBoundaryResult;
	using QMudAccessibleTextUtils::wordBoundaryInLine;
	QString announcement;
	switch (action)
	{
	case OutputReviewAction::PreviousLine:
	case OutputReviewAction::NextLine:
		if (continuing)
			position.line =
			    qBound(0, position.line + (action == OutputReviewAction::PreviousLine ? -1 : 1), lastLine);
		position.column = 0;
		announcement    = lines.at(position.line).text;
		if (std::ranges::all_of(announcement, [](const QChar ch) { return ch.isSpace(); }))
			announcement = QStringLiteral("Blank");
		break;
	case OutputReviewAction::PreviousWord:
	case OutputReviewAction::NextWord:
	{
		const bool previous = action == OutputReviewAction::PreviousWord;
		for (int line = position.line; line >= 0 && line <= lastLine; line += previous ? -1 : 1)
		{
			const QString     &lineText = lines.at(line).text;
			const int          column   = line == position.line ? position.column
			                              : previous            ? sizeToInt(lineText.size())
			                                                    : -1;
			TextBoundaryResult word     = wordBoundaryInLine(
			    lineText, column, previous ? TextBoundaryQuery::Before : TextBoundaryQuery::After);
			if (!word.text.isEmpty())
			{
				position     = {line, word.startOffset};
				announcement = std::move(word.text);
				break;
			}
		}
		break;
	}
	case OutputReviewAction::LineStart:
		position.column = 0;
		announcement    = lines.at(position.line).text;
		break;
	case OutputReviewAction::LineEnd:
	{
		const QString &lineText = lines.at(position.line).text;
		position.column         = sizeToInt(lineText.size());
		announcement = wordBoundaryInLine(lineText, position.column, TextBoundaryQuery::Before).text;
		break;
	}
	case OutputReviewAction::Live:
	case OutputReviewAction::Count:
		return;
	}

	m_outputKeyboardReview =
	    OutputKeyboardReview{position, captureOutputKeyboardReviewSource(lines, position)};
	m_accessibleOutputReviewActive                   = false;
	m_accessibleOutputReviewTargetKind               = AccessibleOutputReviewTargetKind::None;
	m_accessibleOutputReviewLastNotifiedCursorOffset = -1;
	m_accessibleOutputReviewLastNotifiedScrollValue  = -1;

	const AccessibleOutputReviewSpeechTarget speechTarget = accessibleOutputReviewSpeechTarget();
	const int                                offset =
	    QAccessible::isActive()
	        ? saturatedAccessibleAdd(accessibleOutputOffsetForLine(lines, position.line), position.column)
	        : -1;
	notifyAccessibleOutputReviewTarget(offset, announcement, speechTarget);
}

void WorldView::updateAccessibleOutputReviewCursor(const bool forceNotify) const
{
	if (!m_scrollbackSplitActive)
	{
		clearAccessibleOutputReviewCursor();
		return;
	}

	m_accessibleOutputReviewActive                        = true;
	m_accessibleOutputReviewTargetKind                    = AccessibleOutputReviewTargetKind::SplitTopPane;
	const AccessibleOutputReviewSpeechTarget speechTarget = accessibleOutputReviewSpeechTarget();
	if (!accessibleOutputCursorEventsEnabled(speechTarget) ||
	    (speechTarget == AccessibleOutputReviewSpeechTarget::QtAccessibility && !QAccessible::isActive()))
	{
		m_accessibleOutputReviewLastNotifiedCursorOffset = -1;
		m_accessibleOutputReviewLastNotifiedScrollValue  = -1;
		return;
	}

	const NativeOutputRenderLines &lines     = nativeOutputRenderLines();
	const int                      lineIndex = accessibleOutputReviewLineIndexForTopPane(lines);
	const int cursorOffset = lineIndex >= 0 ? accessibleOutputOffsetForLine(lines, lineIndex)
	                                        : accessibleOutputCharacterCount(lines);
	const NativeOutputScrollState scrollState = nativeOutputScrollState(m_output);
	const int                     scrollValue = scrollState.valid ? scrollState.value : -1;
	const bool changed = m_accessibleOutputReviewLastNotifiedCursorOffset != cursorOffset ||
	                     m_accessibleOutputReviewLastNotifiedScrollValue != scrollValue;
	m_accessibleOutputReviewLastNotifiedCursorOffset = cursorOffset;
	m_accessibleOutputReviewLastNotifiedScrollValue  = scrollValue;
	if (changed || forceNotify)
		notifyAccessibleOutputReviewTarget(
		    cursorOffset, lineIndex >= 0 ? lines.at(lineIndex).text : QString(), speechTarget);
}

void WorldView::clearAccessibleOutputReviewCursor() const
{
	if (!m_accessibleOutputReviewActive && m_accessibleOutputReviewLastNotifiedCursorOffset < 0 &&
	    m_accessibleOutputReviewLastNotifiedScrollValue < 0)
		return;

	const bool wasActive               = m_accessibleOutputReviewActive;
	m_accessibleOutputReviewActive     = false;
	m_accessibleOutputReviewTargetKind = AccessibleOutputReviewTargetKind::None;
	if (!QAccessible::isActive())
	{
		m_accessibleOutputReviewLastNotifiedCursorOffset = -1;
		m_accessibleOutputReviewLastNotifiedScrollValue  = -1;
		return;
	}

	const int  cursorOffset = accessibleOutputCursorPosition();
	const bool changed      = wasActive && m_accessibleOutputReviewLastNotifiedCursorOffset != cursorOffset;
	m_accessibleOutputReviewLastNotifiedCursorOffset = -1;
	m_accessibleOutputReviewLastNotifiedScrollValue  = -1;
	if (changed && accessibleOutputCursorEventsEnabled())
		notifyAccessibleOutputCaretMoved(cursorOffset);
}

void WorldView::setAccessibleOutputCursorPosition(const int cursorOffset) const
{
	const AccessibleOutputReviewSpeechTarget speechTarget = accessibleOutputReviewSpeechTarget();
	if (!accessibleOutputCursorEventsEnabled(speechTarget))
		return;
	if (!m_output)
		return;

	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return;

	ensureAccessibleOutputLineIndex(lines);
	const QMudAccessibleTextUtils::LineOffsetIndex &map = m_accessibleOutputLineIndex;
	if (map.isEmpty())
		return;

	const int                                   boundedOffset = qBound(0, cursorOffset, map.characterCount());
	const QMudAccessibleTextUtils::TextPosition position      = map.positionForOffset(boundedOffset);
	const int lineIndex = qBound(0, position.line, sizeToInt(lines.size()) - 1);
	scrollNativeOutputRangeIntoView(m_output, lineIndex, lineIndex, false);
	m_accessibleOutputReviewActive                   = true;
	m_accessibleOutputReviewTargetKind               = AccessibleOutputReviewTargetKind::Transient;
	m_accessibleOutputReviewLastNotifiedCursorOffset = boundedOffset;
	m_accessibleOutputReviewLastNotifiedScrollValue  = -1;
	notifyAccessibleOutputCaretMoved(boundedOffset);
}

void WorldView::notifyAccessibleOutputCaretMoved(const int cursorOffset) const
{
	if (!QAccessible::isActive() || !m_nativeOutputCanvas || !m_nativeOutputCanvas->isVisible())
		return;
	QAccessibleTextCursorEvent event(m_nativeOutputCanvas, cursorOffset);
	QAccessible::updateAccessibility(&event);
}

void WorldView::notifyAccessibleOutputSelectionCleared() const
{
	if (!QAccessible::isActive() || !accessibleOutputCursorEventsEnabled() || !m_nativeOutputCanvas ||
	    !m_nativeOutputCanvas->isVisible())
		return;
	const int                     cursorOffset = accessibleOutputCursorPosition();
	QAccessibleTextSelectionEvent event(m_nativeOutputCanvas, cursorOffset, cursorOffset);
	QAccessible::updateAccessibility(&event);
}

void WorldView::notifyAccessibleOutputReviewTarget(const int cursorOffset, const QString &announcement,
                                                   const AccessibleOutputReviewSpeechTarget speechTarget,
                                                   const int selectionStart, const int selectionEnd) const
{
	const QString spokenText = trimLeadingAnnouncementBreaks(announcement);
	if (speechTarget == AccessibleOutputReviewSpeechTarget::MushReader && m_runtime)
		static_cast<void>(m_runtime->speakMushReaderReviewText(spokenText));

	notifyAccessibleOutputCaretMoved(cursorOffset);
	if (!QAccessible::isActive() || !m_nativeOutputCanvas || !m_nativeOutputCanvas->isVisible())
		return;

	if (selectionStart >= 0 && selectionEnd >= selectionStart)
	{
		QAccessibleTextSelectionEvent selectionEvent(m_nativeOutputCanvas, selectionStart, selectionEnd);
		QAccessible::updateAccessibility(&selectionEvent);
	}

	if (speechTarget == AccessibleOutputReviewSpeechTarget::QtAccessibility && !spokenText.isEmpty())
	{
		QAccessibleAnnouncementEvent announcementEvent(m_nativeOutputCanvas, spokenText);
		announcementEvent.setPoliteness(QAccessible::AnnouncementPoliteness::Assertive);
		QAccessible::updateAccessibility(&announcementEvent);
	}
}

void WorldView::notifyAccessibleOutputReviewRangeTarget(
    const NativeOutputRenderLines &lines, const int lineIndex, const int cursorOffset,
    const int selectionStart, const int selectionEnd, const AccessibleOutputReviewTargetKind targetKind) const
{
	if (lineIndex < 0 || lineIndex >= lines.size())
		return;
	const AccessibleOutputReviewSpeechTarget speechTarget = accessibleOutputReviewSpeechTarget();
	if (!accessibleOutputCursorEventsEnabled(speechTarget) ||
	    (speechTarget == AccessibleOutputReviewSpeechTarget::QtAccessibility && !QAccessible::isActive()))
		return;

	m_accessibleOutputReviewActive                   = true;
	m_accessibleOutputReviewTargetKind               = targetKind;
	m_accessibleOutputReviewLastNotifiedCursorOffset = cursorOffset;
	m_accessibleOutputReviewLastNotifiedScrollValue  = -1;
	notifyAccessibleOutputReviewTarget(cursorOffset, lines.at(lineIndex).text, speechTarget, selectionStart,
	                                   selectionEnd);
}

void WorldView::notifyAccessibleOutputSelectionReviewTarget(const NativeOutputRenderLines &lines,
                                                            const int lineIndex, const int startColumn,
                                                            const int endColumn) const
{
	if (lines.isEmpty() || lineIndex < 0 || lineIndex >= lines.size())
		return;

	const int textSize       = sizeToInt(lines.at(lineIndex).text.size());
	const int boundedStart   = qBound(0, startColumn, textSize);
	const int boundedEnd     = qBound(boundedStart, endColumn, textSize);
	const int lineOffset     = accessibleOutputOffsetForLine(lines, lineIndex);
	const int selectionStart = saturatedAccessibleAdd(lineOffset, boundedStart);
	const int selectionEnd   = saturatedAccessibleAdd(lineOffset, boundedEnd);
	notifyAccessibleOutputReviewRangeTarget(lines, lineIndex, selectionStart, selectionStart, selectionEnd,
	                                        AccessibleOutputReviewTargetKind::Selection);
}

void WorldView::clearAccessibleOutputSelectionReviewState() const
{
	if (!m_accessibleOutputReviewActive && m_accessibleOutputReviewLastNotifiedCursorOffset < 0)
		return;
	if (m_accessibleOutputReviewTargetKind != AccessibleOutputReviewTargetKind::Selection)
		return;
	if (!m_scrollbackSplitActive)
	{
		clearAccessibleOutputReviewCursor();
		return;
	}

	const NativeOutputRenderLines &lines     = nativeOutputRenderLines();
	const int                      lineIndex = accessibleOutputReviewLineIndexForTopPane(lines);
	const int cursorOffset = lineIndex >= 0 ? accessibleOutputOffsetForLine(lines, lineIndex)
	                                        : accessibleOutputCharacterCount(lines);
	const NativeOutputScrollState scrollState = nativeOutputScrollState(m_output);
	const int                     scrollValue = scrollState.valid ? scrollState.value : -1;
	const bool changed                 = m_accessibleOutputReviewLastNotifiedCursorOffset != cursorOffset ||
	                                     m_accessibleOutputReviewLastNotifiedScrollValue != scrollValue;
	m_accessibleOutputReviewActive     = true;
	m_accessibleOutputReviewTargetKind = AccessibleOutputReviewTargetKind::SplitTopPane;
	m_accessibleOutputReviewLastNotifiedCursorOffset = cursorOffset;
	m_accessibleOutputReviewLastNotifiedScrollValue  = scrollValue;
	if (changed && accessibleOutputCursorEventsEnabled())
		notifyAccessibleOutputCaretMoved(cursorOffset);
}

int WorldView::accessibleOutputReviewCursorPositionForTopPane() const
{
	const NativeOutputRenderLines &lines     = nativeOutputRenderLines();
	const int                      lineIndex = accessibleOutputReviewLineIndexForTopPane(lines);
	return lineIndex >= 0 ? accessibleOutputOffsetForLine(lines, lineIndex)
	                      : accessibleOutputCharacterCount(lines);
}

int WorldView::accessibleOutputReviewLineIndexForTopPane(const NativeOutputRenderLines &lines) const
{
	return accessibleOutputReviewLineIndexForPane(m_output, lines);
}

int WorldView::accessibleOutputReviewLineIndexForPane(const WrapTextBrowser         *view,
                                                      const NativeOutputRenderLines &lines) const
{
	if (lines.isEmpty() || !view || !view->viewport())
		return -1;

	const NativeOutputScrollState scrollState = nativeOutputScrollState(view);
	if (!scrollState.valid)
		return -1;

	const QRect viewportRect = view->viewport()->rect();
	if (viewportRect.isEmpty())
		return -1;

	const bool   wrapEnabled          = view->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int    wrapWidthPixels      = nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int    localWrapWidthPixels = nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int    lineSpacingSetting   = qMax(0, m_lineSpacing);
	const QFont &layoutFont           = view->font();
	ensureNativeLayoutCaches(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting, layoutFont);
	if (m_nativeLayoutHeightIndex.size() != lines.size())
		return -1;

	const int  lineCount = sizeToInt(lines.size());
	const auto visibleTop =
	    static_cast<qreal>(qBound(scrollState.minimum, scrollState.value, scrollState.maximum));
	const qreal visibleBottom  = visibleTop + static_cast<qreal>(viewportRect.height());
	const int   firstCandidate = qBound(0, nativeLayoutLineAtY(visibleTop), lineCount - 1);
	const int   lastCandidate =
	    qBound(firstCandidate, nativeLayoutLineAtY(qMax(visibleTop, visibleBottom - 1.0)), lineCount - 1);
	static_cast<void>(ensureNativeLayoutRange(lines, qMax(0, firstCandidate - 2),
	                                          qMin(lineCount - 1, lastCandidate + 2), wrapWidthPixels,
	                                          localWrapWidthPixels, lineSpacingSetting, layoutFont));
	if (m_nativeLayoutHeightIndex.size() == lines.size())
	{
		const int firstExact = qBound(0, nativeLayoutLineAtY(visibleTop), lineCount - 1);
		const int lastExact =
		    qBound(firstExact, nativeLayoutLineAtY(qMax(visibleTop, visibleBottom - 1.0)), lineCount - 1);
		int    bestLine          = -1;
		qreal  bestVisibleHeight = 0.0;
		qint64 rowCursor         = m_nativeLayoutHeightIndex.rowPrefixAt(firstExact);
		for (int i = firstExact; i <= lastExact; ++i)
		{
			const qreal lineTop = m_nativeLayoutHeightIndex.rowAdvance().yForRows(rowCursor);
			rowCursor += m_nativeLayoutHeightIndex.rowCountAt(i);
			const qreal lineBottom        = m_nativeLayoutHeightIndex.rowAdvance().yForRows(rowCursor);
			const qreal visibleLineTop    = qMax(lineTop, visibleTop);
			const qreal visibleLineBottom = qMin(lineBottom, visibleBottom);
			const qreal visibleHeight     = visibleLineBottom - visibleLineTop;
			if (visibleHeight <= 0.0)
				continue;
			if (lineTop >= visibleTop && lineBottom <= visibleBottom)
				return i;
			if (visibleHeight > bestVisibleHeight)
			{
				bestVisibleHeight = visibleHeight;
				bestLine          = i;
			}
		}
		if (bestLine >= 0)
			return bestLine;
	}
	return firstCandidate;
}

int WorldView::accessibleOutputOffsetForLine(const NativeOutputRenderLines &lines, const int lineIndex) const
{
	if (lines.isEmpty())
		return 0;
	ensureAccessibleOutputLineIndex(lines);
	return m_accessibleOutputLineIndex.offsetForPosition({lineIndex, 0});
}

int WorldView::accessibleOutputCharacterCount(const NativeOutputRenderLines &lines) const
{
	ensureAccessibleOutputLineIndex(lines);
	return m_accessibleOutputLineIndex.characterCount();
}

WorldView::NativeOutputPanePaintState *
WorldView::nativeOutputPanePaintStateForView(const WrapTextBrowser *view) const
{
	if (view == m_output)
		return &m_nativePrimaryPaintState;
	if (view == m_liveOutput)
		return &m_nativeLivePaintState;
	return nullptr;
}

void WorldView::refreshNativeOutputPanePaintStateFromLayout(const WrapTextBrowser *view,
                                                            const QRect &paneRect, const int scrollY,
                                                            const int                      scrollMax,
                                                            const NativeOutputRenderLines &lines) const
{
	NativeOutputPanePaintState *const state = nativeOutputPanePaintStateForView(view);
	if (!state)
		return;
	static_cast<void>(captureNativeOutputPanePaintState(*state, paneRect, scrollY, scrollMax, lines));
}

bool WorldView::captureNativeOutputPanePaintState(NativeOutputPanePaintState &state, const QRect &paneRect,
                                                  const int scrollY, const int scrollMax,
                                                  const NativeOutputRenderLines &lines) const
{
	if (paneRect.isEmpty())
	{
		state = {};
		return false;
	}

	QVector<int>     visibleLineIndexes;
	QVector<quint64> visibleLineKeys;
	QVector<quint64> visibleLinePaintHashes;
	QVector<qint64>  visibleFirstRuntimeLineNumbers;
	QVector<qint64>  visibleLastRuntimeLineNumbers;
	QVector<int>     visibleLineTops;
	QVector<int>     visibleLineBottoms;
	if (!lines.isEmpty() && m_nativeLayoutHeightIndex.size() == lines.size() &&
	    m_nativeLayoutSlots.size() == lines.size())
	{
		const auto visibleTop       = static_cast<qreal>(scrollY);
		const auto visibleBottom    = static_cast<qreal>(scrollY + paneRect.height() - 1);
		int        firstVisibleLine = nativeLayoutLineAtY(visibleTop);
		int        lastVisibleLine  = qMin(sizeToInt(lines.size()) - 1, nativeLayoutLineAtY(visibleBottom));
		if (firstVisibleLine <= lastVisibleLine)
		{
			visibleLineIndexes.reserve(lastVisibleLine - firstVisibleLine + 1);
			visibleLineKeys.reserve(lastVisibleLine - firstVisibleLine + 1);
			visibleLinePaintHashes.reserve(lastVisibleLine - firstVisibleLine + 1);
			visibleFirstRuntimeLineNumbers.reserve(lastVisibleLine - firstVisibleLine + 1);
			visibleLastRuntimeLineNumbers.reserve(lastVisibleLine - firstVisibleLine + 1);
			visibleLineTops.reserve(lastVisibleLine - firstVisibleLine + 1);
			visibleLineBottoms.reserve(lastVisibleLine - firstVisibleLine + 1);
			qint64 rowCursor      = m_nativeLayoutHeightIndex.rowPrefixAt(firstVisibleLine);
			qreal  visibleLineTop = m_nativeLayoutHeightIndex.rowAdvance().yForRows(rowCursor);
			for (int i = firstVisibleLine; i <= lastVisibleLine; ++i)
			{
				const NativeOutputRenderLine &line = lines.at(i);
				rowCursor += m_nativeLayoutHeightIndex.rowCountAt(i);
				const qreal visibleLineBottom = m_nativeLayoutHeightIndex.rowAdvance().yForRows(rowCursor);
				visibleLineIndexes.push_back(i);
				visibleLineKeys.push_back(m_nativeLayoutSlots.at(i).runtimeLineKey);
				quint64 paintHash =
				    hashCombine(m_nativeLayoutSlots.at(i).lineContentHash, static_cast<quint64>(line.flags));
				paintHash = hashCombine(paintHash, static_cast<quint64>(line.fadeTimestamp.isValid()));
				if (line.fadeTimestamp.isValid())
					paintHash =
					    hashCombine(paintHash, static_cast<quint64>(line.fadeTimestamp.toMSecsSinceEpoch()));
				visibleLinePaintHashes.push_back(paintHash);
				visibleFirstRuntimeLineNumbers.push_back(line.firstRuntimeLineNumber);
				visibleLastRuntimeLineNumbers.push_back(line.lastRuntimeLineNumber);
				visibleLineTops.push_back(static_cast<int>(std::round(visibleLineTop - visibleTop)));
				visibleLineBottoms.push_back(static_cast<int>(std::round(visibleLineBottom - visibleTop)));
				visibleLineTop = visibleLineBottom;
			}
		}
	}

	state.paneRect                       = paneRect;
	state.scrollY                        = scrollY;
	state.scrollMax                      = scrollMax;
	state.renderRevision                 = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	state.visibleLineIndexes             = std::move(visibleLineIndexes);
	state.visibleLineKeys                = std::move(visibleLineKeys);
	state.visibleLinePaintHashes         = std::move(visibleLinePaintHashes);
	state.visibleFirstRuntimeLineNumbers = std::move(visibleFirstRuntimeLineNumbers);
	state.visibleLastRuntimeLineNumbers  = std::move(visibleLastRuntimeLineNumbers);
	state.visibleLineTops                = std::move(visibleLineTops);
	state.visibleLineBottoms             = std::move(visibleLineBottoms);
	state.valid                          = true;
	return true;
}

void WorldView::updateNativeOutputPanePaintState(const WrapTextBrowser *view, const QRect &paneRect,
                                                 const QRegion &paintedRegion, const int scrollY,
                                                 const int                      scrollMax,
                                                 const NativeOutputRenderLines &lines) const
{
	NativeOutputPanePaintState *const state = nativeOutputPanePaintStateForView(view);
	if (!state || paneRect.isEmpty())
		return;

	const bool fullPanePainted = QRegion(paneRect).subtracted(paintedRegion).isEmpty();
	if (m_nativeOutputScrollBlitPending && view == m_output)
		return;
	const bool confirmsCurrentPane =
	    state->valid && state->paneRect == paneRect && state->scrollY == scrollY &&
	    state->renderRevision == m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	if (!fullPanePainted && !confirmsCurrentPane)
		return;

	refreshNativeOutputPanePaintStateFromLayout(view, paneRect, scrollY, scrollMax, lines);
	if (view == m_output)
		m_nativeOutputScrollChanges = {};
}

void WorldView::accumulateNativeOutputScrollChanges(const NativeRenderCacheDelta &delta) const
{
	const NativeOutputPanePaintState &source =
	    m_nativeOutputScrollBlitPending ? m_nativeOutputScrollBlitTargetState : m_nativePrimaryPaintState;
	const auto discard = [this] { m_nativeOutputScrollChanges = {}; };
	if (!m_outputPresentationExposed || !source.valid || source.renderRevision == 0 ||
	    delta.headLineMutated || delta.oldLineCount < 0 || delta.newLineCount < 0 ||
	    delta.headTrimCount < 0 || delta.headTrimCount > delta.oldLineCount)
	{
		discard();
		return;
	}

	const int retainedLineCount = delta.oldLineCount - delta.headTrimCount;
	int       firstDirtyLine    = 0;
	switch (delta.kind)
	{
	case NativeRenderCacheDeltaKind::TailAppend:
	case NativeRenderCacheDeltaKind::HeadTrimTailAppend:
		if ((delta.kind == NativeRenderCacheDeltaKind::TailAppend && delta.headTrimCount != 0) ||
		    delta.newLineCount < retainedLineCount)
		{
			discard();
			return;
		}
		firstDirtyLine = qMax(0, retainedLineCount - (delta.tailLineMutated ? 1 : 0));
		break;
	case NativeRenderCacheDeltaKind::RuntimeRangeRestitch:
		// Incoming-line completion can describe an append as an empty tail replacement after trimming.
		// Only suffix replacements preserve the same prefix geometry as the append path.
		if (delta.replaceFirstLine < 0 || delta.replaceFirstLine > retainedLineCount ||
		    delta.removedLineCount != retainedLineCount - delta.replaceFirstLine ||
		    delta.insertedLineCount < 0 || delta.replaceFirstLine > delta.newLineCount ||
		    delta.insertedLineCount != delta.newLineCount - delta.replaceFirstLine)
		{
			discard();
			return;
		}
		firstDirtyLine = delta.replaceFirstLine;
		break;
	case NativeRenderCacheDeltaKind::Unknown:
	case NativeRenderCacheDeltaKind::FullReset:
	case NativeRenderCacheDeltaKind::TailRemove:
	case NativeRenderCacheDeltaKind::HeadMutation:
	case NativeRenderCacheDeltaKind::RuntimeLineRestitch:
		discard();
		return;
	}

	auto &changes = m_nativeOutputScrollChanges;
	if (changes.revision != delta.fromRevision || changes.fromRevision != source.renderRevision ||
	    changes.lineCount != delta.oldLineCount)
	{
		if (source.renderRevision != delta.fromRevision)
		{
			discard();
			return;
		}
		changes = {delta.fromRevision, delta.fromRevision, delta.oldLineCount, delta.oldLineCount};
	}
	changes.firstDirtyLine = qMin(qMax(0, changes.firstDirtyLine - delta.headTrimCount), firstDirtyLine);
	changes.lineCount      = delta.newLineCount;
	changes.revision       = delta.revision;
}

void WorldView::clearNativeOutputScrollBlitState() const
{
	m_nativeOutputScrollChanges           = {};
	m_nativePrimaryPaintState.valid       = false;
	m_nativeOutputScrollBlitPending       = false;
	m_nativeOutputScrollBlitTargetState   = {};
	m_nativeOutputScrollBlitRepaintRegion = {};
}

void WorldView::completeNativeOutputScrollBlitPaint(const QRegion &paintedRegion) const
{
	if (!m_nativeOutputScrollBlitPending || paintedRegion.isEmpty())
		return;
	m_nativeOutputScrollBlitRepaintRegion -= paintedRegion;
	if (!m_nativeOutputScrollBlitRepaintRegion.isEmpty())
		return;

	NativeOutputPanePaintState completedState = std::move(m_nativeOutputScrollBlitTargetState);
	clearNativeOutputScrollBlitState();
	if (completedState.valid &&
	    completedState.renderRevision == m_nativeRenderModel->m_nativeRenderLineCacheRevision)
	{
		m_nativePrimaryPaintState = std::move(completedState);
	}
	else
		requestNativeOutputRepaint();
}

void WorldView::primeNativeOutputCaches() const
{
	if (!m_output || !m_output->viewport() || !m_nativeOutputCanvas)
		return;
	if (!m_outputPresentationExposed)
		return;
	if (!isVisible() || !m_output->viewport()->isVisible())
		return;
	if (m_runtime && !m_runtime->isActive())
		return;

	const QRect viewportRect = m_output->viewport()->rect();
	if (viewportRect.width() <= 0 || viewportRect.height() <= 0)
		return;

	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return;

	const bool  wrapEnabled          = m_output->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int   wrapWidthPixels      = nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int   localWrapWidthPixels = nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int   lineSpacingSetting   = qMax(0, m_lineSpacing);
	const QFont layoutFont           = m_output->font();
	if (!nativeLayoutCacheReadyFor(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
	                               layoutFont))
	{
		ensureNativeLayoutCaches(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
		                         layoutFont);
	}
}

void WorldView::setOutputPresentationExposed(const bool exposed)
{
	if (m_outputPresentationExposed == exposed)
		return;

	static_cast<void>(nativeOutputScrollState(m_output));
	static_cast<void>(nativeOutputScrollState(m_liveOutput));
	if (!exposed)
	{
		m_outputPresentationExposed   = false;
		m_nativeOutputPaintPlan.valid = false;
		clearNativeOutputScrollBlitState();
		if (m_nativeOutputCanvas)
			m_nativeOutputCanvas->setUpdatesEnabled(false);
		if (m_outputScrollBar)
			m_outputScrollBar->setUpdatesEnabled(false);
		return;
	}

	m_outputPresentationExposed = true;
	QScopedValueRollback forcePresentation(m_forceOutputPresentation, true);
	applyNativeOutputScrollPresentation();
	if (m_outputScrollBar)
		m_outputScrollBar->setVisible(m_outputScrollBarWanted);
	if (m_outputContainer && m_outputContainer->layout())
		static_cast<void>(m_outputContainer->layout()->activate());
	if (m_nativeOutputCanvas)
		m_nativeOutputCanvas->setUpdatesEnabled(true);
	if (m_outputScrollBar)
		m_outputScrollBar->setUpdatesEnabled(true);
	m_nativePrimaryPaintState           = {};
	m_nativeLivePaintState              = {};
	m_outputPresentationRepaintDeferred = false;
	m_pendingSemanticOutputRepaint      = SemanticOutputRepaint::Full;
	releaseSemanticOutputRepaint();
}

bool WorldView::outputPresentationExposed() const
{
	return m_outputPresentationExposed;
}

QRect WorldView::nativeOutputPaneRect(const WrapTextBrowser *view) const
{
	if (!m_nativeOutputCanvas || !view || !view->viewport())
		return {};
	const QPoint globalTopLeft = view->viewport()->mapToGlobal(QPoint(0, 0));
	return {m_nativeOutputCanvas->mapFromGlobal(globalTopLeft), view->viewport()->size()};
}

QRect WorldView::nativeOutputSelectionFallbackRepaintRect(const WrapTextBrowser *sourceView) const
{
	QRect repaintRect;
	appendValidRepaintRect(repaintRect, nativeOutputPaneRect(sourceView));
	if (m_output && m_output->isVisible())
		appendValidRepaintRect(repaintRect, nativeOutputPaneRect(m_output));
	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
		appendValidRepaintRect(repaintRect, nativeOutputPaneRect(m_liveOutput));
	return repaintRect;
}

QRect WorldView::nativeOutputSelectionRepaintRect(const NativeOutputSelectionState &selection) const
{
	if (!selection.hasSelection)
		return {};
	if (selection.renderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
		return nativeOutputSelectionFallbackRepaintRect(selection.sourceView);

	const int selectionStartLine = qMin(selection.start.line, selection.end.line);
	const int selectionEndLine   = qMax(selection.start.line, selection.end.line);
	if (selectionStartLine < 0 || selectionEndLine < selectionStartLine)
		return nativeOutputSelectionFallbackRepaintRect(selection.sourceView);

	QRect repaintRect;
	auto  appendPaneSelectionRect =
	    [this, &repaintRect, selectionStartLine, selectionEndLine](const WrapTextBrowser *view)
	{
		if (!view || !view->isVisible())
			return;
		const QRect paneRect = nativeOutputPaneRect(view);
		if (paneRect.isEmpty())
			return;

		const NativeOutputPanePaintState *const state     = nativeOutputPanePaintStateForView(view);
		const QScrollBar *const                 scrollBar = view->verticalScrollBar();
		const int currentScrollY = scrollBar ? qMax(0, scrollBar->value()) : qMax(0, outputScrollPosition());
		const int currentScrollMax = scrollBar ? qMax(0, scrollBar->maximum()) : 0;
		const int currentEffectiveScroll =
		    currentScrollMax > 0 ? qBound(0, currentScrollY, currentScrollMax) : 0;
		const bool stateUsable =
		    state && state->valid &&
		    state->renderRevision == m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
		    state->paneRect == paneRect && state->scrollY == currentEffectiveScroll &&
		    state->scrollMax == currentScrollMax &&
		    state->visibleLineIndexes.size() == state->visibleLineTops.size() &&
		    state->visibleLineIndexes.size() == state->visibleLineBottoms.size();
		if (!stateUsable)
		{
			appendValidRepaintRect(repaintRect, paneRect);
			return;
		}

		QRect paneSelectionRect;
		for (int i = 0; i < state->visibleLineIndexes.size(); ++i)
		{
			const int lineIndex = state->visibleLineIndexes.at(i);
			if (lineIndex < selectionStartLine || lineIndex > selectionEndLine)
				continue;
			const int   top    = paneRect.top() + state->visibleLineTops.at(i) - 2;
			const int   bottom = paneRect.top() + state->visibleLineBottoms.at(i) + 2;
			const QRect lineRect(paneRect.left(), top, paneRect.width(), qMax(1, bottom - top));
			appendValidRepaintRect(paneSelectionRect, lineRect);
		}
		paneSelectionRect = paneSelectionRect.intersected(paneRect);
		if (!paneSelectionRect.isEmpty())
			appendValidRepaintRect(repaintRect, paneSelectionRect);
	};

	appendPaneSelectionRect(m_output);
	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
		appendPaneSelectionRect(m_liveOutput);
	return repaintRect;
}

bool WorldView::nativeServerSideWrapActive() const
{
	return m_runtime && m_runtime->isConnected() && m_runtime->isNawsNegotiated();
}

int WorldView::nativeWrapWidthPixels(const int viewportWidth, const bool wrapEnabled) const
{
	if (!wrapEnabled)
		return 1000000;
	if (nativeServerSideWrapActive())
		return 1000000;
	if (!m_outputPresentationExposed && m_nativeLayoutCacheValid && m_nativeLayoutCachedWrapWidth > 0)
		return m_nativeLayoutCachedWrapWidth;
	return qMax(1, viewportWidth);
}

int WorldView::nativeLocalWrapWidthPixels(const int viewportWidth, const bool wrapEnabled) const
{
	if (!wrapEnabled)
		return 1000000;
	if (nativeServerSideWrapActive())
		return 1000000;
	if (!m_outputPresentationExposed && m_nativeLayoutCacheValid && m_nativeLayoutCachedLocalWrapWidth > 0)
		return m_nativeLayoutCachedLocalWrapWidth;
	return qMax(1, viewportWidth);
}

quint64 WorldView::nativeLineContentHash(const NativeOutputRenderLine &line)
{
	quint64 seed = 1469598103934665603ULL;
	seed         = hashCombine(seed, hashStringContent(line.text));
	seed         = hashCombine(seed, static_cast<quint64>(line.spans.size()));
	for (const WorldRuntime::StyleSpan &span : line.spans)
	{
		seed = hashCombine(seed, static_cast<quint64>(span.length));
		seed = hashCombine(seed, static_cast<quint64>(span.actionType));
		seed = hashCombine(seed, static_cast<quint64>(span.bold ? 1 : 0));
		seed = hashCombine(seed, static_cast<quint64>(span.underline ? 1 : 0));
		seed = hashCombine(seed, static_cast<quint64>(span.italic ? 1 : 0));
		seed = hashCombine(seed, static_cast<quint64>(span.strike ? 1 : 0));
		seed = hashCombine(seed, static_cast<quint64>(span.inverse ? 1 : 0));
		seed = hashCombine(seed, static_cast<quint64>(span.fore.isValid() ? span.fore.rgba() : 0));
		seed = hashCombine(seed, static_cast<quint64>(span.back.isValid() ? span.back.rgba() : 0));
		seed = hashCombine(seed, static_cast<quint64>(!span.action.isEmpty() ? 1 : 0));
	}
	return seed;
}

void WorldView::recordNativeAppendDiagnostic(const NativeAppendDiagnosticKind kind,
                                             const int runtimeStartIndex, const int rebuiltRuntimeCount) const
{
#ifdef NDEBUG
	Q_UNUSED(kind);
	Q_UNUSED(runtimeStartIndex);
	Q_UNUSED(rebuiltRuntimeCount);
	Q_UNUSED(m_nativeTailAppendDiag);
#else
	if (rebuiltRuntimeCount <= 0)
		return;

	NativeAppendDiagnosticBucket *bucket = nullptr;
	switch (kind)
	{
	case NativeAppendDiagnosticKind::TailAppend:
		bucket = &m_nativeTailAppendDiag;
		break;
	case NativeAppendDiagnosticKind::NonContiguousTailAppend:
		bucket = &m_nativeNonContiguousTailAppendDiag;
		break;
	case NativeAppendDiagnosticKind::HeadTrimTailAppend:
		bucket = &m_nativeHeadTrimAppendDiag;
		break;
	case NativeAppendDiagnosticKind::TailRestitch:
		bucket = &m_nativeTailRestitchAppendDiag;
		break;
	case NativeAppendDiagnosticKind::RangeRestitch:
		bucket = &m_nativeRangeRestitchAppendDiag;
		break;
	case NativeAppendDiagnosticKind::SoftCacheInvalid:
		bucket = &m_nativeSoftCacheInvalidDiag;
		break;
	case NativeAppendDiagnosticKind::SoftRuntimeDisjoint:
		bucket = &m_nativeSoftRuntimeDisjointDiag;
		break;
	case NativeAppendDiagnosticKind::SoftNonContiguousNoOverlap:
		bucket = &m_nativeSoftNonContiguousNoOverlapDiag;
		break;
	case NativeAppendDiagnosticKind::SoftRestitchFailure:
		bucket = &m_nativeSoftRestitchFailureDiag;
		break;
	case NativeAppendDiagnosticKind::SoftAppendStartOutOfRange:
		bucket = &m_nativeSoftAppendStartOutOfRangeDiag;
		break;
	case NativeAppendDiagnosticKind::FullRebuild:
		bucket = &m_nativeFullRebuildAppendDiag;
		break;
	}

	++bucket->count;
	bucket->minStart = bucket->minStart < 0 ? runtimeStartIndex : qMin(bucket->minStart, runtimeStartIndex);
	bucket->rebuiltTotal += rebuiltRuntimeCount;
	bucket->rebuiltMax = qMax(bucket->rebuiltMax, rebuiltRuntimeCount);
#endif
}

void WorldView::recordNativeRestitchFailureDiagnostic(const NativeRestitchFailureDiagnosticKind kind,
                                                      const int runtimeStartIndex) const
{
#ifdef NDEBUG
	Q_UNUSED(kind);
	Q_UNUSED(runtimeStartIndex);
	Q_UNUSED(m_nativeRestitchFailRangeDropMissDiag);
#else
	NativeAppendDiagnosticBucket *bucket = nullptr;
	switch (kind)
	{
	case NativeRestitchFailureDiagnosticKind::RangeHeadTrim:
		bucket = &m_nativeRestitchFailRangeHeadTrimDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::RangeEmpty:
		bucket = &m_nativeRestitchFailRangeEmptyDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::RangeDropMiss:
		bucket = &m_nativeRestitchFailRangeDropMissDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::RangeAppendNoChange:
		bucket = &m_nativeRestitchFailRangeAppendNoChangeDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::LineHiddenOrOpen:
		bucket = &m_nativeRestitchFailLineHiddenOrOpenDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::LineRenderMiss:
		bucket = &m_nativeRestitchFailLineRenderMissDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::LineComposite:
		bucket = &m_nativeRestitchFailLineCompositeDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::TailIndexMiss:
		bucket = &m_nativeRestitchFailTailIndexMissDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::TailAppendNoChange:
		bucket = &m_nativeRestitchFailTailAppendNoChangeDiag;
		break;
	case NativeRestitchFailureDiagnosticKind::HeadTrim:
		bucket = &m_nativeRestitchFailHeadTrimDiag;
		break;
	}

	++bucket->count;
	bucket->minStart = bucket->minStart < 0 ? runtimeStartIndex : qMin(bucket->minStart, runtimeStartIndex);
#endif
}

void WorldView::logAndResetNativeAppendDiagnostics() const
{
#ifdef NDEBUG
	Q_UNUSED(m_nativeTailAppendDiag);
#else
	QStringList parts;
	auto        appendPart = [&parts](const QString &label, const NativeAppendDiagnosticBucket &bucket)
	{
		if (bucket.count <= 0)
			return;
		parts.push_back(QStringLiteral("%1=%2/%3/%4/%5")
		                    .arg(label)
		                    .arg(bucket.count)
		                    .arg(bucket.minStart)
		                    .arg(bucket.rebuiltTotal)
		                    .arg(bucket.rebuiltMax));
	};

	appendPart(QStringLiteral("tail"), m_nativeTailAppendDiag);
	appendPart(QStringLiteral("noncontigTail"), m_nativeNonContiguousTailAppendDiag);
	appendPart(QStringLiteral("headTail"), m_nativeHeadTrimAppendDiag);
	appendPart(QStringLiteral("tailRestitch"), m_nativeTailRestitchAppendDiag);
	appendPart(QStringLiteral("rangeRestitch"), m_nativeRangeRestitchAppendDiag);
	appendPart(QStringLiteral("softInvalid"), m_nativeSoftCacheInvalidDiag);
	appendPart(QStringLiteral("softDisjoint"), m_nativeSoftRuntimeDisjointDiag);
	appendPart(QStringLiteral("softNoOverlap"), m_nativeSoftNonContiguousNoOverlapDiag);
	appendPart(QStringLiteral("softRestitch"), m_nativeSoftRestitchFailureDiag);
	appendPart(QStringLiteral("softAppendIndex"), m_nativeSoftAppendStartOutOfRangeDiag);
	appendPart(QStringLiteral("full"), m_nativeFullRebuildAppendDiag);

	if (!parts.isEmpty())
		qInfo().noquote().nospace() << "[QMud][NativeAppend] " << parts.join(QLatin1Char(' '));

	QStringList restitchParts;
	auto        appendRestitchPart =
	    [&restitchParts](const QString &label, const NativeAppendDiagnosticBucket &bucket)
	{
		if (bucket.count <= 0)
			return;
		restitchParts.push_back(QStringLiteral("%1=%2/%3").arg(label).arg(bucket.count).arg(bucket.minStart));
	};
	appendRestitchPart(QStringLiteral("rangeHeadTrim"), m_nativeRestitchFailRangeHeadTrimDiag);
	appendRestitchPart(QStringLiteral("rangeEmpty"), m_nativeRestitchFailRangeEmptyDiag);
	appendRestitchPart(QStringLiteral("rangeDropMiss"), m_nativeRestitchFailRangeDropMissDiag);
	appendRestitchPart(QStringLiteral("rangeNoChange"), m_nativeRestitchFailRangeAppendNoChangeDiag);
	appendRestitchPart(QStringLiteral("lineHiddenOpen"), m_nativeRestitchFailLineHiddenOrOpenDiag);
	appendRestitchPart(QStringLiteral("lineRenderMiss"), m_nativeRestitchFailLineRenderMissDiag);
	appendRestitchPart(QStringLiteral("lineComposite"), m_nativeRestitchFailLineCompositeDiag);
	appendRestitchPart(QStringLiteral("tailIndexMiss"), m_nativeRestitchFailTailIndexMissDiag);
	appendRestitchPart(QStringLiteral("tailNoChange"), m_nativeRestitchFailTailAppendNoChangeDiag);
	appendRestitchPart(QStringLiteral("headTrim"), m_nativeRestitchFailHeadTrimDiag);
	if (!restitchParts.isEmpty())
		qInfo().noquote().nospace() << "[QMud][RestitchFail] " << restitchParts.join(QLatin1Char(' '));

	m_nativeTailAppendDiag                      = {};
	m_nativeNonContiguousTailAppendDiag         = {};
	m_nativeHeadTrimAppendDiag                  = {};
	m_nativeTailRestitchAppendDiag              = {};
	m_nativeRangeRestitchAppendDiag             = {};
	m_nativeSoftCacheInvalidDiag                = {};
	m_nativeSoftRuntimeDisjointDiag             = {};
	m_nativeSoftNonContiguousNoOverlapDiag      = {};
	m_nativeSoftRestitchFailureDiag             = {};
	m_nativeSoftAppendStartOutOfRangeDiag       = {};
	m_nativeFullRebuildAppendDiag               = {};
	m_nativeRestitchFailRangeHeadTrimDiag       = {};
	m_nativeRestitchFailRangeEmptyDiag          = {};
	m_nativeRestitchFailRangeDropMissDiag       = {};
	m_nativeRestitchFailRangeAppendNoChangeDiag = {};
	m_nativeRestitchFailLineHiddenOrOpenDiag    = {};
	m_nativeRestitchFailLineRenderMissDiag      = {};
	m_nativeRestitchFailLineCompositeDiag       = {};
	m_nativeRestitchFailTailIndexMissDiag       = {};
	m_nativeRestitchFailTailAppendNoChangeDiag  = {};
	m_nativeRestitchFailHeadTrimDiag            = {};
#endif
}

void WorldView::extendNativeRuntimeLineRange(NativeOutputRenderLine &line, const qint64 lineNumber,
                                             const qint64 runtimeLineIndex, const int renderStart,
                                             const int prefixLength, const int textLength)
{
	if (lineNumber <= 0)
		return;
	const qint64 previousFirstRuntimeLine = line.firstRuntimeLineNumber;
	if (line.firstRuntimeLineNumber <= 0 || lineNumber < line.firstRuntimeLineNumber)
		line.firstRuntimeLineNumber = lineNumber;
	if (line.lastRuntimeLineNumber <= 0 || lineNumber > line.lastRuntimeLineNumber)
		line.lastRuntimeLineNumber = lineNumber;
	if (line.compositeRuntimeSourceSpans.isEmpty() && previousFirstRuntimeLine > 0 &&
	    previousFirstRuntimeLine != lineNumber)
	{
		WorldOutputRenderModel::RuntimeSourceSpan firstSource;
		firstSource.lineNumber   = previousFirstRuntimeLine;
		firstSource.prefixStart  = 0;
		firstSource.prefixLength = line.simpleRuntimePrefixLength;
		firstSource.textStart    = line.simpleRuntimePrefixLength;
		firstSource.textLength   = line.simpleRuntimeTextLength;
		line.compositeRuntimeSourceSpans.push_back(firstSource);
		line.simpleRuntimePrefixLength = 0;
		line.simpleRuntimeTextLength   = 0;
	}
	if (line.compositeRuntimeSourceSpans.isEmpty() ||
	    line.compositeRuntimeSourceSpans.constLast().lineNumber != lineNumber)
	{
		WorldOutputRenderModel::RuntimeSourceSpan source;
		source.lineNumber   = lineNumber;
		source.prefixStart  = renderStart;
		source.prefixLength = prefixLength;
		source.textStart    = renderStart + prefixLength;
		source.textLength   = textLength;
		line.compositeRuntimeSourceSpans.push_back(source);
	}
	line.sourceRuntimeLineKey = nativeRuntimeLineKey(line);
	if (runtimeLineIndex >= 0)
	{
		if (line.firstRuntimeLineIndex < 0)
			line.firstRuntimeLineIndex = runtimeLineIndex;
	}
}

bool WorldView::nativeRuntimeLineRangeContains(const NativeOutputRenderLine &line, const qint64 lineNumber)
{
	if (lineNumber <= 0)
		return false;
	if (line.firstRuntimeLineNumber > 0 && line.lastRuntimeLineNumber > 0 &&
	    (lineNumber < line.firstRuntimeLineNumber || lineNumber > line.lastRuntimeLineNumber))
	{
		return false;
	}
	if (!line.compositeRuntimeSourceSpans.isEmpty())
	{
		return std::ranges::any_of(line.compositeRuntimeSourceSpans,
		                           [lineNumber](const WorldOutputRenderModel::RuntimeSourceSpan &source)
		                           { return source.lineNumber == lineNumber; });
	}
	if (line.firstRuntimeLineNumber <= 0 || line.lastRuntimeLineNumber <= 0)
		return false;
	return line.firstRuntimeLineNumber <= lineNumber && line.lastRuntimeLineNumber >= lineNumber;
}

QPair<qint64, qint64> WorldView::nativeRuntimeLineRange(const NativeOutputRenderLine &line)
{
	return {line.firstRuntimeLineNumber, line.lastRuntimeLineNumber};
}

QVector<qint64> WorldView::nativeRuntimeLineNumbers(const NativeOutputRenderLine &line)
{
	if (!line.compositeRuntimeSourceSpans.isEmpty())
	{
		QVector<qint64> lineNumbers;
		lineNumbers.reserve(line.compositeRuntimeSourceSpans.size());
		for (const WorldOutputRenderModel::RuntimeSourceSpan &source : line.compositeRuntimeSourceSpans)
			lineNumbers.push_back(source.lineNumber);
		return lineNumbers;
	}
	QVector<qint64> lineNumbers;
	if (line.firstRuntimeLineNumber > 0)
		lineNumbers.push_back(line.firstRuntimeLineNumber);
	if (line.lastRuntimeLineNumber > 0 && line.lastRuntimeLineNumber != line.firstRuntimeLineNumber)
		lineNumbers.push_back(line.lastRuntimeLineNumber);
	return lineNumbers;
}

int WorldView::nativeRenderIndexForRuntimeLineNumber(const qint64 lineNumber, const bool searchFromTail) const
{
	if (lineNumber <= 0)
		return -1;

	const int renderLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
	if (renderLineCount <= 0)
		return -1;

	constexpr int kBoundedRenderLineLookupCount = 256;
	auto findInRange = [this, lineNumber](const int firstIndex, const int lastIndex, const bool reverse)
	{
		if (reverse)
		{
			for (int renderIndex = lastIndex; renderIndex >= firstIndex; --renderIndex)
			{
				if (nativeRuntimeLineRangeContains(
				        std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(renderIndex),
				        lineNumber))
					return renderIndex;
			}
			return -1;
		}

		for (int renderIndex = firstIndex; renderIndex <= lastIndex; ++renderIndex)
		{
			if (nativeRuntimeLineRangeContains(
			        std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(renderIndex), lineNumber))
				return renderIndex;
		}
		return -1;
	};

	if (searchFromTail)
	{
		const int boundedFirstIndex = qMax(0, renderLineCount - kBoundedRenderLineLookupCount);
		if (const int renderIndex = findInRange(boundedFirstIndex, renderLineCount - 1, true);
		    renderIndex >= 0)
		{
			return renderIndex;
		}
		return boundedFirstIndex > 0 ? findInRange(0, boundedFirstIndex - 1, true) : -1;
	}

	const int boundedLastIndex = qMin(renderLineCount - 1, kBoundedRenderLineLookupCount - 1);
	if (const int renderIndex = findInRange(0, boundedLastIndex, false); renderIndex >= 0)
		return renderIndex;
	return boundedLastIndex + 1 < renderLineCount
	           ? findInRange(boundedLastIndex + 1, renderLineCount - 1, false)
			   : -1;
}

quint64 WorldView::nativeRuntimeLineKey(const QVector<qint64> &lineNumbers,
                                        const qint64           firstRuntimeLineNumber,
                                        const qint64           lastRuntimeLineNumber)
{
	quint64 seed = 1469598103934665603ULL;
	seed         = hashCombine(seed, static_cast<quint64>(lineNumbers.size()));
	if (lineNumbers.isEmpty())
	{
		seed = hashCombine(seed, static_cast<quint64>(firstRuntimeLineNumber));
		seed = hashCombine(seed, static_cast<quint64>(lastRuntimeLineNumber));
		return seed;
	}
	for (const qint64 lineNumber : lineNumbers)
		seed = hashCombine(seed, static_cast<quint64>(lineNumber));
	return seed;
}

quint64 WorldView::nativeRuntimeLineKey(const NativeOutputRenderLine &line)
{
	if (line.sourceRuntimeLineKey != 0)
		return line.sourceRuntimeLineKey;
	return nativeRuntimeLineKey(nativeRuntimeLineNumbers(line), line.firstRuntimeLineNumber,
	                            line.lastRuntimeLineNumber);
}

QVector<WorldRuntime::StyleSpan> WorldView::nativePartialOutputSpansForText() const
{
	QVector<WorldRuntime::StyleSpan> partialSpans;
	if (!m_nativeRenderModel->m_nativeHasPartialOutput ||
	    m_nativeRenderModel->m_nativePartialOutputText.isEmpty())
		return partialSpans;

	if (m_nativeRenderModel->m_nativePartialOutputSpans.isEmpty())
	{
		WorldRuntime::StyleSpan span;
		span.length = sizeToInt(m_nativeRenderModel->m_nativePartialOutputText.size());
		if (m_output)
		{
			span.fore = m_output->palette().color(QPalette::Text);
			span.back =
			    m_outputBackground.isValid() ? m_outputBackground : m_output->palette().color(QPalette::Base);
		}
		partialSpans.push_back(span);
		return partialSpans;
	}

	partialSpans.reserve(m_nativeRenderModel->m_nativePartialOutputSpans.size());
	for (const WorldRuntime::StyleSpan &span : m_nativeRenderModel->m_nativePartialOutputSpans)
	{
		if (span.length > 0)
			partialSpans.push_back(span);
	}
	return partialSpans;
}

bool WorldView::nativeRenderBaseCacheMatchesCurrentSource() const
{
	if (!m_nativeRenderModel->m_nativeRenderLineCacheValid)
		return false;
	if (m_nativeRenderModel->m_nativeRuntimeTailRestitchPending ||
	    m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex >= 0 ||
	    m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex >= 0 ||
	    m_nativeRenderModel->m_nativeRuntimeAppendPending ||
	    m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending > 0)
		return false;

	if (m_nativeRenderModel->m_nativeRenderLineCacheSource == NativeRenderCacheSource::Standalone)
		return true;
	if (!m_runtime)
		return false;

	const auto &runtimeLines = m_runtime->lines();
	if (m_nativeRenderModel->m_nativeRenderLineCacheSource == NativeRenderCacheSource::RuntimePinned)
		return !m_nativeRenderModel->m_nativeRenderLineCache.isEmpty() || runtimeLines.isEmpty();
	if (m_nativeRenderModel->m_nativeRenderLineCacheSource != NativeRenderCacheSource::RuntimeLive)
		return false;
	if (runtimeLines.isEmpty())
		return m_nativeRenderModel->m_nativeCachedRuntimeCount == 0 &&
		       m_nativeRenderModel->m_nativeCachedRuntimeFirstLineNumber == 0 &&
		       m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber == 0;
	if (m_nativeRenderModel->m_nativeCachedRuntimeCount != runtimeLines.size())
		return false;
	if (m_nativeRenderModel->m_nativeCachedRuntimeFirstLineNumber != runtimeLines.first().lineNumber ||
	    m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber != runtimeLines.last().lineNumber)
	{
		return false;
	}
	if (m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn != runtimeLines.last().hardReturn)
		return false;
	return lineEntriesEquivalentForCache(runtimeLines.first(),
	                                     m_nativeRenderModel->m_nativeCachedRuntimeFirstEntry) &&
	       lineEntriesEquivalentForCache(runtimeLines.last(),
	                                     m_nativeRenderModel->m_nativeCachedRuntimeLastEntry);
}

bool WorldView::nativePartialRenderLineOverlayCurrent(const QVector<WorldRuntime::StyleSpan> &partialSpans,
                                                      const bool appendToLastBaseLine) const
{
	return m_nativeRenderModel->m_nativePartialRenderLineApplied &&
	       m_nativeRenderModel->m_nativePartialRenderLineSourceRevision ==
	           m_nativeRenderModel->m_nativePartialOutputRevision &&
	       m_nativeRenderModel->m_nativePartialRenderLineEffectiveRevision ==
	           m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
	       m_nativeRenderModel->m_nativePartialRenderLineAppended == (!appendToLastBaseLine) &&
	       m_nativeRenderModel->m_nativePartialRenderLineText ==
	           m_nativeRenderModel->m_nativePartialOutputText &&
	       styleSpanVectorsEquivalent(m_nativeRenderModel->m_nativePartialRenderLineSpans, partialSpans) &&
	       m_nativeRenderModel->m_nativePartialRenderBaseLastHardReturn ==
	           m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn;
}

void WorldView::removeNativePartialRenderLineOverlay() const
{
	if (!m_nativeRenderModel->m_nativePartialRenderLineApplied)
		return;

	const int  oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
	const bool tailMutated  = !m_nativeRenderModel->m_nativePartialRenderLineAppended;
	if (m_nativeRenderModel->m_nativePartialRenderLineAppended)
	{
		if (!m_nativeRenderModel->m_nativeRenderLineCache.isEmpty())
		{
			recordNativeRenderTextEdit(oldLineCount - 1, nativeRenderTextRange(oldLineCount - 1, 1), {});
			m_nativeRenderModel->m_nativeRenderLineCache.removeLast();
		}
	}
	else if (!m_nativeRenderModel->m_nativeRenderLineCache.isEmpty())
	{
		const QVector<QString> removedText = nativeRenderTextRange(oldLineCount - 1, 1);
		m_nativeRenderModel->m_nativeRenderLineCache.last() =
		    std::move(m_nativeRenderModel->m_nativePartialRenderLineBaseTail);
		recordNativeRenderTextEdit(oldLineCount - 1, removedText, nativeRenderTextRange(oldLineCount - 1, 1));
	}

	m_nativeRenderModel->m_nativePartialRenderLineApplied           = false;
	m_nativeRenderModel->m_nativePartialRenderLineAppended          = false;
	m_nativeRenderModel->m_nativePartialRenderBaseLastHardReturn    = true;
	m_nativeRenderModel->m_nativePartialRenderLineEffectiveRevision = 0;
	m_nativeRenderModel->m_nativePartialRenderLineBaseTail          = {};
	m_nativeRenderModel->m_nativePartialRenderLineText.clear();
	m_nativeRenderModel->m_nativePartialRenderLineSpans.clear();
	m_nativeRenderModel->m_nativePartialRenderLineSourceRevision = 0;

	bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::TailRemove, oldLineCount, tailMutated, 0, 0,
	                                  false, true);
}

void WorldView::applyNativePartialRenderLineOverlay() const
{
	const QVector<WorldRuntime::StyleSpan> partialSpans = nativePartialOutputSpansForText();
	if (partialSpans.isEmpty())
	{
		removeNativePartialRenderLineOverlay();
		return;
	}

	const bool appendToLastBaseLine = !m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn &&
	                                  !m_nativeRenderModel->m_nativeRenderLineCache.isEmpty();
	if (nativePartialRenderLineOverlayCurrent(partialSpans, appendToLastBaseLine))
	{
		if (!m_nativeRenderModel->m_nativeRenderLineCache.isEmpty())
			m_nativeRenderModel->m_nativeRenderLineCache.last().fadeTimestamp =
			    QDateTime::currentDateTimeUtc();
		return;
	}

	removeNativePartialRenderLineOverlay();

	const int oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
	m_nativeRenderModel->m_nativePartialRenderLineText  = m_nativeRenderModel->m_nativePartialOutputText;
	m_nativeRenderModel->m_nativePartialRenderLineSpans = partialSpans;
	m_nativeRenderModel->m_nativePartialRenderLineSourceRevision =
	    m_nativeRenderModel->m_nativePartialOutputRevision;
	m_nativeRenderModel->m_nativePartialRenderLineAppended = !appendToLastBaseLine;
	m_nativeRenderModel->m_nativePartialRenderBaseLastHardReturn =
	    m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn;

	if (appendToLastBaseLine)
	{
		const int              tailIndex   = oldLineCount - 1;
		const QVector<QString> removedText = nativeRenderTextRange(tailIndex, 1);
		m_nativeRenderModel->m_nativePartialRenderLineBaseTail =
		    m_nativeRenderModel->m_nativeRenderLineCache.last();
		NativeOutputRenderLine &line = m_nativeRenderModel->m_nativeRenderLineCache.last();
		line.text += m_nativeRenderModel->m_nativePartialOutputText;
		line.flags |= WorldRuntime::LineOutput;
		line.fadeTimestamp = QDateTime::currentDateTimeUtc();
		line.spans.reserve(line.spans.size() + partialSpans.size());
		for (const WorldRuntime::StyleSpan &span : partialSpans)
			line.spans.push_back(span);
		line.visualHash = nativeLineContentHash(line);
		recordNativeRenderTextEdit(tailIndex, removedText, nativeRenderTextRange(tailIndex, 1));
	}
	else
	{
		NativeOutputRenderLine renderLine;
		renderLine.text          = m_nativeRenderModel->m_nativePartialOutputText;
		renderLine.spans         = partialSpans;
		renderLine.fadeTimestamp = QDateTime::currentDateTimeUtc();
		renderLine.flags         = WorldRuntime::LineOutput;
		renderLine.visualHash    = nativeLineContentHash(renderLine);
		m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(renderLine));
		recordNativeRenderTextEdit(oldLineCount, {}, nativeRenderTextRange(oldLineCount, 1));
	}

	m_nativeRenderModel->m_nativePartialRenderLineApplied = true;
	bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::TailAppend, oldLineCount,
	                                  appendToLastBaseLine, 0, 0, false, true);
	m_nativeRenderModel->m_nativePartialRenderLineEffectiveRevision =
	    m_nativeRenderModel->m_nativeRenderLineCacheRevision;
}

const WorldView::NativeOutputRenderLines &WorldView::finalizeNativeOutputRenderLines() const
{
	if (!m_nativeRenderModel->m_nativeHasPartialOutput ||
	    m_nativeRenderModel->m_nativePartialOutputText.isEmpty())
		removeNativePartialRenderLineOverlay();
	else
		applyNativePartialRenderLineOverlay();
	const NativeOutputRenderLines &lines = m_nativeRenderModel->m_nativeRenderLineCache;
	if (const WorldView *const owner = outputKeyboardReviewOwnerForRenderUpdate();
	    owner && owner->m_runtimeOutputMutationBatchDepth == 0 &&
	    owner->m_outputKeyboardReview->needsSourceResolution)
	{
		static_cast<void>(owner->outputKeyboardReviewPosition(lines));
	}
	return lines;
}

quint64 WorldView::nativeLayoutStyleKey() const
{
	quint64 seed = 1099511628211ULL;
	seed         = hashCombine(seed, static_cast<quint64>(m_hyperlinkColour.rgba()));
	seed         = hashCombine(seed, static_cast<quint64>(m_showBold ? 1 : 0));
	seed         = hashCombine(seed, static_cast<quint64>(m_showItalic ? 1 : 0));
	seed         = hashCombine(seed, static_cast<quint64>(m_showUnderline ? 1 : 0));
	seed         = hashCombine(seed, static_cast<quint64>(m_alternativeInverse ? 1 : 0));
	seed         = hashCombine(seed, static_cast<quint64>(m_useCustomLinkColour ? 1 : 0));
	seed         = hashCombine(seed, static_cast<quint64>(m_underlineHyperlinks ? 1 : 0));
	seed         = hashCombine(seed, static_cast<quint64>(nativeServerSideWrapActive() ? 1 : 0));
	return seed;
}

QVector<QTextLayout::FormatRange> WorldView::buildNativeFormatRanges(const NativeOutputRenderLine &line,
                                                                     const QFont &layoutFont) const
{
	Q_UNUSED(layoutFont);
	QVector<QTextLayout::FormatRange> ranges;
	if (line.spans.isEmpty() || line.text.isEmpty())
		return ranges;

	ranges.reserve(line.spans.size());
	QColor defaultBackground;
	if (m_output)
	{
		defaultBackground =
		    m_outputBackground.isValid() ? m_outputBackground : m_output->palette().color(QPalette::Base);
	}

	const int textSize = sizeToInt(line.text.size());
	int       offset   = 0;
	for (const WorldRuntime::StyleSpan &span : line.spans)
	{
		const int rawLength = qMax(0, span.length);
		if (rawLength <= 0)
			continue;
		if (offset >= textSize)
			break;
		const int remaining  = qMax(0, textSize - offset);
		const int spanLength = qMin(rawLength, remaining);
		if (spanLength <= 0)
			break;

		QColor foreground           = span.fore;
		QColor background           = span.back;
		bool   useDefaultForeground = false;
		if (span.inverse)
		{
			qSwap(foreground, background);
			if (m_alternativeInverse && span.bold)
				qSwap(foreground, background);
		}

		const bool hasLinkAction = isActionLinkType(span.actionType) && !span.action.isEmpty() &&
		                           !hasUnresolvedMxpTextEntityReference(span.action);
		if (!foreground.isValid())
		{
			if (hasLinkAction && m_useCustomLinkColour && m_hyperlinkColour.isValid())
				foreground = m_hyperlinkColour;
			else
				useDefaultForeground = true;
		}

		const bool boldActive            = span.bold && m_showBold;
		const bool italicActive          = span.italic && m_showItalic;
		const bool spanUnderlineActive   = span.underline && m_showUnderline;
		const bool linkUnderlineActive   = hasLinkAction && m_underlineHyperlinks;
		const bool underlineActive       = spanUnderlineActive || linkUnderlineActive;
		const bool strikeActive          = span.strike;
		const bool hasForegroundOverride = !useDefaultForeground && foreground.isValid();
		const bool hasBackgroundOverride =
		    background.isValid() && (!defaultBackground.isValid() || background != defaultBackground);
		const bool hasFontOverride = boldActive || italicActive || underlineActive || strikeActive;
		if (!hasFontOverride && !hasForegroundOverride && !hasBackgroundOverride)
		{
			offset += rawLength;
			continue;
		}

		QTextCharFormat format;
		if (boldActive)
			format.setFontWeight(static_cast<int>(QFont::Bold));
		if (italicActive)
			format.setFontItalic(true);
		if (underlineActive)
			format.setFontUnderline(true);
		if (strikeActive)
			format.setFontStrikeOut(true);
		if (hasForegroundOverride)
			format.setForeground(foreground);
		if (hasBackgroundOverride)
			format.setBackground(background);

		if (!ranges.isEmpty())
		{
			QTextLayout::FormatRange &last = ranges.last();
			if (last.start + last.length == offset && last.format == format)
			{
				last.length += spanLength;
				offset += rawLength;
				continue;
			}
		}

		QTextLayout::FormatRange range;
		range.start  = offset;
		range.length = spanLength;
		range.format = format;
		ranges.push_back(range);

		offset += rawLength;
	}
	return ranges;
}

WorldView::NativeRowAdvance WorldView::nativeRowAdvance(const QFont &font, const int lineSpacingSetting)
{
	return {static_cast<qint64>(qMax(1, QFontMetrics(font).lineSpacing())) *
	        (100 + static_cast<qint64>(qMax(0, lineSpacingSetting)))};
}

qreal WorldView::NativeRowAdvance::yForRows(const qint64 rows) const
{
	return (static_cast<qreal>(rows) * static_cast<qreal>(hundredths)) / 100.0;
}

qint64 WorldView::NativeRowAdvance::rowAtY(const qreal y, const qint64 totalRows) const
{
	if (totalRows <= 0)
		return 0;
	Q_ASSERT(hundredths > 0);
	const qreal bounded = qBound<qreal>(0.0, y, yForRows(totalRows));
	if (bounded >= yForRows(totalRows))
		return totalRows - 1;
	const qreal estimate = std::floor((bounded * 100.0) / static_cast<qreal>(hundredths));
	qint64      row = static_cast<qint64>(qBound<qreal>(0.0, estimate, static_cast<qreal>(totalRows - 1)));
	// Resolve rounding against the same forward boundaries used by all geometry readers.
	while (row > 0 && yForRows(row) > bounded)
		--row;
	while (row + 1 < totalRows && yForRows(row + 1) <= bounded)
		++row;
	Q_ASSERT(yForRows(row) <= bounded);
	Q_ASSERT(row + 1 == totalRows || bounded < yForRows(row + 1));
	return row;
}

qsizetype WorldView::NativeLayoutHeightIndex::size() const
{
	return m_visualRows.size();
}

bool WorldView::NativeLayoutHeightIndex::isEmpty() const
{
	return m_visualRows.isEmpty();
}

qreal WorldView::NativeLayoutHeightIndex::heightAt(const int index) const
{
	return m_rowAdvance.yForRows(rowCountAt(index));
}

int WorldView::NativeLayoutHeightIndex::rowCountAt(const int index) const
{
	return index >= 0 && index < sizeToInt(size()) ? m_visualRows.at(index) : 0;
}

qint64 WorldView::NativeLayoutHeightIndex::rowPrefixAt(const int index) const
{
	const int bounded = qBound(0, index, sizeToInt(size()));
	if (bounded == 0)
		return 0;
	if (bounded == sizeToInt(size()))
		return m_blockTree.at(1).rows;
	int       first = 0;
	const int block = blockForLine(bounded - 1, &first);
	return blockRowPrefix(block) + sumRows(first, bounded - first);
}

qreal WorldView::NativeLayoutHeightIndex::prefixHeightAt(const int index) const
{
	return m_rowAdvance.yForRows(rowPrefixAt(index));
}

qreal WorldView::NativeLayoutHeightIndex::totalHeight() const
{
	return m_rowAdvance.yForRows(m_blockCount > 0 ? m_blockTree.at(1).rows : 0);
}

qint64 WorldView::NativeLayoutHeightIndex::rowAtY(const qreal y) const
{
	return m_rowAdvance.rowAtY(y, m_blockCount > 0 ? m_blockTree.at(1).rows : 0);
}

int WorldView::NativeLayoutHeightIndex::lineAtY(const qreal y) const
{
	if (isEmpty())
		return 0;
	if (y >= totalHeight() || m_blockTree.at(1).rows == 0)
		return sizeToInt(size()) - 1;
	const qint64 row    = rowAtY(y);
	qint64       prefix = 0;
	const int    block  = blockForRow(row, &prefix);
	const int    first  = blockLengthPrefix(block);
	const int    end    = first + blockAt(block).lines;
	for (int line = first; line < end; ++line)
	{
		prefix += m_visualRows.at(line);
		if (row < prefix)
			return line;
	}
	qFatal("Native output row index does not contain the selected visual row");
}

void WorldView::NativeLayoutHeightIndex::clear()
{
	m_visualRows.clear();
	m_blockTree.clear();
	m_blockCapacity  = 0;
	m_firstBlockSlot = 0;
	m_blockCount     = 0;
	m_rowAdvance     = NativeRowAdvance{100};
}

void WorldView::NativeLayoutHeightIndex::reserve(const qsizetype count)
{
	Q_ASSERT(count >= 0);
	m_visualRows.reserve(count);
	// Two short edge blocks and a spare slot fit without growth during rotation.
	ensureBlockCapacity(sizeToInt(count) / kMinimumBlockSize + 3);
}

void WorldView::NativeLayoutHeightIndex::append(const int rows)
{
	const int bounded = qMax(0, rows);
	m_visualRows.push_back(bounded);
	if (m_blockCount > 0)
	{
		BlockAggregate last = blockAt(m_blockCount - 1);
		if (last.lines < kBlockSize)
		{
			++last.lines;
			last.rows += bounded;
			setBlockSlot(blockSlot(m_blockCount - 1), last);
			return;
		}
	}
	const BlockAggregate added{1, bounded};
	replaceBlocks(m_blockCount, 0, {&added, 1});
}

void WorldView::NativeLayoutHeightIndex::resize(const qsizetype count, const int defaultRows)
{
	Q_ASSERT(count >= 0);
	const int oldSize = sizeToInt(size());
	const int newSize = sizeToInt(count);
	if (newSize == oldSize)
		return;
	if (newSize < oldSize)
	{
		if (newSize == 0)
		{
			replaceBlocks(0, m_blockCount, {});
			m_visualRows.truncateBack(0);
			return;
		}
		int                  first    = 0;
		const int            last     = blockForLine(newSize - 1, &first);
		const BlockAggregate previous = blockAt(last);
		const BlockAggregate retained{newSize - first,
		                              previous.rows - sumRows(newSize, first + previous.lines - newSize)};
		replaceBlocks(last + 1, m_blockCount - last - 1, {});
		setBlockSlot(blockSlot(last), retained);
		m_visualRows.truncateBack(newSize);
		return;
	}

	reserve(count);
	const int bounded = qMax(0, defaultRows);
	m_visualRows.resize(newSize);
	for (int line = oldSize; line < newSize; ++line)
		m_visualRows[line] = bounded;
	int remaining = newSize - oldSize;
	if (m_blockCount > 0)
	{
		BlockAggregate last  = blockAt(m_blockCount - 1);
		const int      added = qMin(remaining, kBlockSize - last.lines);
		last.lines += added;
		last.rows += static_cast<qint64>(added) * bounded;
		setBlockSlot(blockSlot(m_blockCount - 1), last);
		remaining -= added;
	}
	while (remaining > 0)
	{
		const int            added = qMin(remaining, kBlockSize);
		const BlockAggregate block{added, static_cast<qint64>(added) * bounded};
		replaceBlocks(m_blockCount, 0, {&block, 1});
		remaining -= added;
	}
}

void WorldView::NativeLayoutHeightIndex::assign(const qsizetype count, const NativeRowAdvance advance,
                                                const int defaultRows)
{
	Q_ASSERT(count >= 0);
	const int bounded = qMax(0, defaultRows);
	reserve(count);
	m_visualRows.assign(count, bounded);
	m_rowAdvance = advance;
	Q_ASSERT(advance.hundredths > 0);
	m_blockTree.fill(BlockAggregate{});
	m_firstBlockSlot = 0;
	m_blockCount     = 0;
	for (int first = 0; first < sizeToInt(count);)
	{
		const int length                              = qMin(kBlockSize, sizeToInt(count) - first);
		m_blockTree[m_blockCapacity + m_blockCount++] = {length, sumRows(first, length)};
		first += length;
	}
	for (int node = m_blockCapacity - 1; node > 0; --node)
		updateBlockParent(node);
#ifndef NDEBUG
	++m_blockTreeBuilds;
#endif
}

void WorldView::NativeLayoutHeightIndex::removeFront(const qsizetype count)
{
	const int removed = sizeToInt(qBound<qsizetype>(0, count, size()));
	if (removed == 0)
		return;
	if (removed == sizeToInt(size()))
	{
		replaceBlocks(0, m_blockCount, {});
		m_visualRows.remove(0, removed);
		return;
	}
	int                  first    = 0;
	const int            block    = blockForLine(removed, &first);
	const BlockAggregate previous = blockAt(block);
	const int            retained = first + previous.lines - removed;
	const BlockAggregate newFirst{retained, previous.rows - sumRows(first, removed - first)};
	replaceBlocks(0, block, {});
	setBlockSlot(blockSlot(0), newFirst);
	m_visualRows.remove(0, removed);
}

void WorldView::NativeLayoutHeightIndex::replace(const NativeLayoutTopologyReplacement &replacement)
{
	const int oldSize = sizeToInt(size());
	Q_ASSERT(replacement.first >= 0 && replacement.first <= oldSize);
	Q_ASSERT(replacement.removeCount >= 0 && replacement.removeCount <= oldSize - replacement.first);
	Q_ASSERT(replacement.insertCount >= 0);
	Q_ASSERT(replacement.expectedSize == oldSize - replacement.removeCount + replacement.insertCount);
	const int first    = replacement.first;
	const int removed  = replacement.removeCount;
	const int inserted = replacement.insertCount;
	const int rows     = qMax(0, replacement.defaultVisualRows);
	if (removed == 0 && inserted == 0)
		return;
	if (removed == inserted)
	{
		int blockFirst = 0;
		int block      = blockForLine(first, &blockFirst);
		while (blockFirst < first + inserted)
		{
			BlockAggregate value = blockAt(block);
			const int      end   = qMin(first + inserted, blockFirst + value.lines);
			qint64         delta = 0;
			for (int line = qMax(first, blockFirst); line < end; ++line)
			{
				delta += rows - m_visualRows.at(line);
				m_visualRows[line] = rows;
			}
			value.rows += delta;
			setBlockSlot(blockSlot(block), value);
			blockFirst += value.lines;
			++block;
		}
		return;
	}
	if (first + removed == oldSize)
	{
		resize(first);
		resize(replacement.expectedSize, rows);
		return;
	}

	int       regionFirst = 0;
	const int firstBlock  = blockForLine(first, &regionFirst);
	int       lastBlock   = removed > 0 ? blockForLine(first + removed - 1, nullptr) : firstBlock;
	int       regionSize  = blockLengthPrefix(lastBlock + 1) - regionFirst - removed + inserted;
	if (regionSize > 0 && regionSize < kMinimumBlockSize && firstBlock > 0 && lastBlock + 1 < m_blockCount)
		regionSize += blockAt(++lastBlock).lines;
	const int oldBlockCount  = lastBlock - firstBlock + 1;
	bool      keepBlockCount = static_cast<qint64>(oldBlockCount) * kMinimumBlockSize <= regionSize &&
	                           regionSize <= static_cast<qint64>(oldBlockCount) * kBlockSize;
	if (oldBlockCount == 1 && (firstBlock == 0 || lastBlock + 1 == m_blockCount))
		keepBlockCount = regionSize > 0 && regionSize <= kBlockSize;
	const int newBlockCount =
	    keepBlockCount ? oldBlockCount
		               : sizeToInt((static_cast<qsizetype>(regionSize) + kBlockSize - 1) / kBlockSize);
	m_visualRows.replace({first, removed, inserted}, rows);
	QVector<BlockAggregate> blocks;
	blocks.reserve(newBlockCount);
	int line = regionFirst;
	for (int block = 0; block < newBlockCount; ++block)
	{
		const int length = regionSize / newBlockCount + (block < regionSize % newBlockCount ? 1 : 0);
		blocks.push_back({length, sumRows(line, length)});
		line += length;
	}
	replaceBlocks(firstBlock, oldBlockCount, {blocks.constData(), static_cast<size_t>(blocks.size())});
}

void WorldView::NativeLayoutHeightIndex::setRowCount(const int index, const int rows)
{
	if (index < 0 || index >= sizeToInt(size()))
		return;
	const int bounded  = qMax(0, rows);
	const int previous = m_visualRows.at(index);
	if (previous == bounded)
		return;
	const int      block = blockForLine(index, nullptr);
	BlockAggregate value = blockAt(block);
	value.rows += static_cast<qint64>(bounded) - previous;
	m_visualRows[index] = bounded;
	setBlockSlot(blockSlot(block), value);
}

void WorldView::NativeLayoutHeightIndex::setLayoutSlotRowRange(
    const int firstLine, const int lastLineExclusive,
    const PagedIndexedRingBuffer<NativeLayoutSlot> &layoutSlots)
{
	const int lineCount = std::min(sizeToInt(size()), sizeToInt(layoutSlots.size()));
	const int first     = qBound(0, firstLine, lineCount);
	const int last      = qBound(first, lastLineExclusive, lineCount);
	if (first == last)
		return;
	int blockFirst = 0;
	int block      = blockForLine(first, &blockFirst);
	int line       = first;
	while (line < last)
	{
		BlockAggregate value = blockAt(block);
		const int      end   = qMin(last, blockFirst + value.lines);
		qint64         delta = 0;
		for (; line < end; ++line)
		{
			const int rows     = qMax(1, layoutSlots.at(line).visualRows);
			const int previous = m_visualRows.at(line);
			if (rows == previous)
				continue;
			delta += static_cast<qint64>(rows) - previous;
			m_visualRows[line] = rows;
		}
		value.rows += delta;
		setBlockSlot(blockSlot(block), value);
		blockFirst += value.lines;
		++block;
	}
}

void WorldView::NativeLayoutHeightIndex::swap(NativeLayoutHeightIndex &other) noexcept
{
	m_visualRows.swap(other.m_visualRows);
	m_blockTree.swap(other.m_blockTree);
	std::swap(m_blockCapacity, other.m_blockCapacity);
	std::swap(m_firstBlockSlot, other.m_firstBlockSlot);
	std::swap(m_blockCount, other.m_blockCount);
	std::swap(m_rowAdvance, other.m_rowAdvance);
#ifndef NDEBUG
	std::swap(m_blockTreeBuilds, other.m_blockTreeBuilds);
	std::swap(m_blockTreeWrites, other.m_blockTreeWrites);
	std::swap(m_blockQueryNodes, other.m_blockQueryNodes);
#endif
}

int WorldView::NativeLayoutHeightIndex::blockSlot(const int block) const
{
	return (m_firstBlockSlot + block) & (m_blockCapacity - 1);
}

WorldView::NativeLayoutHeightIndex::BlockAggregate
WorldView::NativeLayoutHeightIndex::blockAt(const int block) const
{
	Q_ASSERT(block >= 0 && block < m_blockCount);
	return m_blockTree.at(m_blockCapacity + blockSlot(block));
}

void WorldView::NativeLayoutHeightIndex::ensureBlockCapacity(const int count)
{
	if (count <= m_blockCapacity)
		return;
	int capacity = qMax(1, m_blockCapacity);
	while (capacity < count)
		capacity *= 2;
	QVector<BlockAggregate> tree(static_cast<qsizetype>(capacity) * 2);
	for (int block = 0; block < m_blockCount; ++block)
		tree[capacity + block] = blockAt(block);
	m_blockTree.swap(tree);
	m_blockCapacity  = capacity;
	m_firstBlockSlot = 0;
	for (int node = capacity - 1; node > 0; --node)
		updateBlockParent(node);
#ifndef NDEBUG
	++m_blockTreeBuilds;
#endif
}

void WorldView::NativeLayoutHeightIndex::updateBlockParent(const int node)
{
	const BlockAggregate left  = m_blockTree.at(node * 2);
	const BlockAggregate right = m_blockTree.at(node * 2 + 1);
	m_blockTree[node]          = {left.lines + right.lines, left.rows + right.rows};
#ifndef NDEBUG
	++m_blockTreeWrites;
#endif
}

void WorldView::NativeLayoutHeightIndex::setBlockSlot(const int slot, const BlockAggregate value)
{
	int                  node     = m_blockCapacity + slot;
	const BlockAggregate previous = m_blockTree.at(node);
	if (previous.lines == value.lines && previous.rows == value.rows)
		return;
	m_blockTree[node] = value;
#ifndef NDEBUG
	++m_blockTreeWrites;
#endif
	for (node /= 2; node > 0; node /= 2)
		updateBlockParent(node);
}

void WorldView::NativeLayoutHeightIndex::replaceBlocks(const int first, const int removeCount,
                                                       const std::span<const BlockAggregate> inserted)
{
	Q_ASSERT(first >= 0 && first <= m_blockCount);
	Q_ASSERT(removeCount >= 0 && removeCount <= m_blockCount - first);
	const int insertCount = static_cast<int>(inserted.size());
	if (removeCount == 0 && insertCount == 0)
		return;
	const int oldCount = m_blockCount;
	const int newCount = oldCount - removeCount + insertCount;
	ensureBlockCapacity(newCount + 1);
	const int oldHead    = m_firstBlockSlot;
	const int suffix     = oldCount - first - removeCount;
	const int difference = insertCount - removeCount;
	if (difference > 0)
	{
		if (first < suffix)
		{
			const int head = (oldHead - difference + m_blockCapacity) & (m_blockCapacity - 1);
			for (int block = 0; block < first; ++block)
			{
				const BlockAggregate value = blockAt(block);
				setBlockSlot((head + block) & (m_blockCapacity - 1), value);
			}
			m_firstBlockSlot = head;
		}
		else
		{
			for (int block = oldCount - 1; block >= first + removeCount; --block)
				setBlockSlot(blockSlot(block + difference), blockAt(block));
		}
	}
	else if (difference < 0)
	{
		const int shrink = -difference;
		if (first < suffix)
		{
			const int head = (oldHead + shrink) & (m_blockCapacity - 1);
			for (int block = first - 1; block >= 0; --block)
			{
				const BlockAggregate value = blockAt(block);
				setBlockSlot((head + block) & (m_blockCapacity - 1), value);
			}
			for (int block = 0; block < shrink; ++block)
				setBlockSlot((oldHead + block) & (m_blockCapacity - 1), {});
			m_firstBlockSlot = head;
		}
		else
		{
			for (int block = first + removeCount; block < oldCount; ++block)
				setBlockSlot(blockSlot(block - shrink), blockAt(block));
			for (int block = newCount; block < oldCount; ++block)
				setBlockSlot(blockSlot(block), {});
		}
	}
	for (int block = 0; block < insertCount; ++block)
		setBlockSlot(blockSlot(first + block), inserted[static_cast<size_t>(block)]);
	m_blockCount = newCount;
	if (newCount == 0)
		m_firstBlockSlot = 0;
}

WorldView::NativeLayoutHeightIndex::BlockAggregate
WorldView::NativeLayoutHeightIndex::physicalBlockRange(int first, int last) const
{
	BlockAggregate left;
	BlockAggregate right;
	for (first += m_blockCapacity, last += m_blockCapacity; first < last; first /= 2, last /= 2)
	{
		if ((first & 1) != 0)
		{
			const BlockAggregate value = m_blockTree.at(first++);
			left.lines += value.lines;
			left.rows += value.rows;
		}
		if ((last & 1) != 0)
		{
			const BlockAggregate value = m_blockTree.at(--last);
			right.lines += value.lines;
			right.rows = value.rows + right.rows;
		}
	}
	return {left.lines + right.lines, left.rows + right.rows};
}

WorldView::NativeLayoutHeightIndex::BlockAggregate
WorldView::NativeLayoutHeightIndex::blockPrefix(const int count) const
{
	Q_ASSERT(count >= 0 && count <= m_blockCount);
	if (count == 0)
		return {};
	const int            end   = m_firstBlockSlot + count;
	const BlockAggregate first = physicalBlockRange(m_firstBlockSlot, qMin(end, m_blockCapacity));
	if (end <= m_blockCapacity)
		return first;
	const BlockAggregate second = physicalBlockRange(0, end - m_blockCapacity);
	return {first.lines + second.lines, first.rows + second.rows};
}

int WorldView::NativeLayoutHeightIndex::findBlockInRange(const int first, const int last, qint64 &remaining,
                                                         const BlockMetric metric, const int node,
                                                         const int low, const int high) const
{
#ifndef NDEBUG
	++m_blockQueryNodes;
#endif
	if (high <= first || low >= last)
		return -1;
	if (first <= low && high <= last)
	{
		const BlockAggregate value  = m_blockTree.at(node);
		const qint64         extent = metric == BlockMetric::Lines ? value.lines : value.rows;
		if (extent <= remaining)
		{
			remaining -= extent;
			return -1;
		}
	}
	if (high - low == 1)
		return low;
	const int middle = low + (high - low) / 2;
	const int found  = findBlockInRange(first, last, remaining, metric, node * 2, low, middle);
	return found >= 0 ? found : findBlockInRange(first, last, remaining, metric, node * 2 + 1, middle, high);
}

int WorldView::NativeLayoutHeightIndex::findBlock(qint64 offset, const BlockMetric metric) const
{
	if (m_blockCount == 0)
		return 0;
	const int end = m_firstBlockSlot + m_blockCount;
	int       slot =
	    findBlockInRange(m_firstBlockSlot, qMin(end, m_blockCapacity), offset, metric, 1, 0, m_blockCapacity);
	if (slot < 0 && end > m_blockCapacity)
		slot = findBlockInRange(0, end - m_blockCapacity, offset, metric, 1, 0, m_blockCapacity);
	return slot < 0 ? m_blockCount - 1 : (slot - m_firstBlockSlot + m_blockCapacity) & (m_blockCapacity - 1);
}

qint64 WorldView::NativeLayoutHeightIndex::sumRows(const int first, const int count) const
{
	qint64 sum = 0;
	for (int line = first; line < first + count; ++line)
		sum += m_visualRows.at(line);
	return sum;
}

int WorldView::NativeLayoutHeightIndex::blockLengthPrefix(const int blockCount) const
{
	return blockPrefix(blockCount).lines;
}

qint64 WorldView::NativeLayoutHeightIndex::blockRowPrefix(const int blockCount) const
{
	return blockPrefix(blockCount).rows;
}

int WorldView::NativeLayoutHeightIndex::blockForLine(const int lineIndex, int *prefixLines) const
{
	const int block = findBlock(qBound(0, lineIndex, qMax(0, sizeToInt(size()) - 1)), BlockMetric::Lines);
	if (prefixLines)
		*prefixLines = blockLengthPrefix(block);
	return block;
}

int WorldView::NativeLayoutHeightIndex::blockForRow(const qint64 row, qint64 *prefixRows) const
{
	const int block = findBlock(row, BlockMetric::Rows);
	if (prefixRows)
		*prefixRows = blockRowPrefix(block);
	return block;
}

bool WorldView::nativeLayoutCacheReadyFor(const NativeOutputRenderLines &lines, const int wrapWidthPixels,
                                          const int localWrapWidthPixels, const int lineSpacingSetting,
                                          const QFont &layoutFont) const
{
	return nativeLayoutRangeStateReadyFor(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
	                                      layoutFont);
}

bool WorldView::nativeLayoutRangeStateReadyFor(const NativeOutputRenderLines &lines,
                                               const int wrapWidthPixels, const int localWrapWidthPixels,
                                               const int lineSpacingSetting, const QFont &layoutFont) const
{
	const NativeRowAdvance lineAdvance = nativeRowAdvance(layoutFont, lineSpacingSetting);
	const quint64          styleKey    = nativeLayoutStyleKey();
	const bool             cacheDimensionsMatch =
	    m_nativeLayoutHeightIndex.size() == lines.size() && m_nativeLayoutSlots.size() == lines.size();
	return m_nativeLayoutCacheValid && cacheDimensionsMatch &&
	       m_nativeLayoutCachedRenderRevision == m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
	       m_nativeLayoutCachedWrapWidth == wrapWidthPixels &&
	       m_nativeLayoutCachedLocalWrapWidth == localWrapWidthPixels &&
	       m_nativeLayoutCachedLineSpacing == lineSpacingSetting &&
	       m_nativeLayoutCachedStyleKey == styleKey && m_nativeLayoutCachedFont == layoutFont &&
	       m_nativeLayoutCachedRowAdvance == lineAdvance;
}

int WorldView::estimateNativeLineRows(const NativeOutputRenderLine &line, const int effectiveWrapWidth,
                                      const QFontMetrics &fontMetrics)
{
	if (line.text.isEmpty())
		return 1;

	if (effectiveWrapWidth >= 1000000)
	{
		return nativeEstimatedHardBreakRows(line.text);
	}

	const int averageCharWidth = qMax(1, fontMetrics.averageCharWidth());
	const int columnsPerRow    = qMax(1, effectiveWrapWidth / averageCharWidth);
	if (nativeTextFitsEstimatedSingleRow(line.text, columnsPerRow))
		return 1;

	int  rows           = 1;
	int  currentColumns = 0;
	int  pendingSpaces  = 0;
	int  wordColumns    = 0;
	auto commitWord     = [&]
	{
		if (wordColumns <= 0)
			return;
		if (currentColumns <= 0)
		{
			currentColumns = wordColumns;
		}
		else if (currentColumns + pendingSpaces + wordColumns <= columnsPerRow)
		{
			currentColumns += pendingSpaces + wordColumns;
		}
		else
		{
			++rows;
			currentColumns = wordColumns;
		}
		pendingSpaces = 0;
		wordColumns   = 0;
	};

	const QChar *data = line.text.constData();
	for (qsizetype index = 0; index < line.text.size(); ++index)
	{
		const ushort code = data[index].unicode();
		if (code == '\n' || code == kNativeLineSeparatorCode)
		{
			commitWord();
			++rows;
			currentColumns = 0;
			pendingSpaces  = 0;
			continue;
		}

		if (nativeEstimatedWhitespace(code))
		{
			commitWord();
			if (currentColumns <= 0)
			{
				++currentColumns;
				if (currentColumns >= columnsPerRow)
				{
					++rows;
					currentColumns = 0;
				}
			}
			else
			{
				++pendingSpaces;
			}
			continue;
		}

		++wordColumns;
	}
	commitWord();
	return qMax(1, rows);
}

void WorldView::commitNativeLayoutCacheState(const int wrapWidthPixels, const int localWrapWidthPixels,
                                             const int lineSpacingSetting, const quint64 styleKey,
                                             const NativeRowAdvance defaultLineAdvance,
                                             const QFont           &layoutFont) const
{
	if (!m_nativeLayoutCacheValid || m_nativeLayoutCachedLineSpacing != lineSpacingSetting ||
	    m_nativeLayoutCachedStyleKey != styleKey || m_nativeLayoutCachedFont != layoutFont)
	{
		m_nativeLayoutCachedContentSalt = nativeLayoutContentSalt(styleKey, lineSpacingSetting, layoutFont);
		++m_nativeLayoutContentSaltComputations;
	}
	m_nativeLayoutCacheValid           = true;
	m_nativeLayoutCachedWrapWidth      = wrapWidthPixels;
	m_nativeLayoutCachedLocalWrapWidth = localWrapWidthPixels;
	m_nativeLayoutCachedLineSpacing    = lineSpacingSetting;
	m_nativeLayoutCachedStyleKey       = styleKey;
	m_nativeLayoutCachedRowAdvance     = defaultLineAdvance;
	m_nativeLayoutCachedFont           = layoutFont;
	m_nativeLayoutCachedRenderRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
}

void WorldView::refreshNativeLayoutMetadataRanges(const NativeOutputRenderLines  &lines,
                                                  const QVector<QPair<int, int>> &ranges,
                                                  const int wrapWidthPixels, const int localWrapWidthPixels,
                                                  const QFont  &layoutFont,
                                                  const quint64 layoutContentSalt) const
{
	if (ranges.isEmpty())
		return;

	const QFontMetrics layoutFontMetrics(layoutFont);
	const int          lineCount = std::min({sizeToInt(lines.size()), sizeToInt(m_nativeLayoutSlots.size()),
	                                         sizeToInt(m_nativeLayoutHeightIndex.size())});
	for (const QPair<int, int> &range : ranges)
	{
		const int boundedFirst = qBound(0, range.first, lineCount);
		const int boundedLast  = qBound(boundedFirst, range.second, lineCount);
		for (int i = boundedFirst; i < boundedLast; ++i)
		{
			++m_nativeLayoutMetadataRefreshes;
			const NativeOutputRenderLine &line = lines.at(i);
			const bool                    hasLocalContent =
			    (line.flags & (WorldRuntime::LineNote | WorldRuntime::LineInput)) != 0;
			const int     effectiveWrapWidth = hasLocalContent ? localWrapWidthPixels : wrapWidthPixels;
			const quint64 visualHash = line.visualHash != 0 ? line.visualHash : nativeLineContentHash(line);
			const quint64 contentHash =
			    nativeLayoutLineCacheHash(visualHash, effectiveWrapWidth, layoutContentSalt);
			NativeLayoutSlot &slot = m_nativeLayoutSlots[i];
			slot.runtimeLineKey    = nativeRuntimeLineKey(line);
			if (slot.lineContentHash != contentHash)
			{
				slot.lineContentHash = contentHash;
				slot.visualRows      = estimateNativeLineRows(line, effectiveWrapWidth, layoutFontMetrics);
				slot.rowsExact       = line.text.isEmpty() ? 1 : 0;
			}
			else if (slot.visualRows <= 0)
			{
				slot.visualRows = estimateNativeLineRows(line, effectiveWrapWidth, layoutFontMetrics);
				slot.rowsExact  = line.text.isEmpty() ? 1 : 0;
			}
		}
		m_nativeLayoutHeightIndex.setLayoutSlotRowRange(boundedFirst, boundedLast, m_nativeLayoutSlots);
	}
	refreshNativeLayoutExactPrefixFrom(qBound(0, ranges.constFirst().first, lineCount));
}

QVector<QPair<int, int>> WorldView::nativeLayoutDirtyRangesForDelta(const NativeRenderCacheDelta &delta)
{
	const int                oldSize = qMax(0, delta.oldLineCount);
	const int                newSize = qMax(0, delta.newLineCount);
	QVector<QPair<int, int>> ranges;
	ranges.reserve(3);
	auto appendRange = [&ranges, newSize](const int first, const int lastExclusive)
	{
		const int boundedFirst = qBound(0, first, newSize);
		const int boundedLast  = qBound(boundedFirst, lastExclusive, newSize);
		if (boundedLast > boundedFirst)
			ranges.push_back({boundedFirst, boundedLast});
	};

	switch (delta.kind)
	{
	case NativeRenderCacheDeltaKind::FullReset:
		appendRange(0, newSize);
		break;
	case NativeRenderCacheDeltaKind::TailAppend:
		if (delta.headLineMutated)
			appendRange(0, 1);
		if (delta.tailLineMutated && oldSize > 0)
			appendRange(oldSize - 1, oldSize);
		appendRange(oldSize, newSize);
		break;
	case NativeRenderCacheDeltaKind::TailRemove:
		if (delta.tailLineMutated)
			appendRange(newSize - 1, newSize);
		break;
	case NativeRenderCacheDeltaKind::HeadMutation:
		if (delta.headLineMutated || delta.headTrimCount <= 0)
			appendRange(0, 1);
		break;
	case NativeRenderCacheDeltaKind::HeadTrimTailAppend:
	{
		const int headTrimCount  = qBound(0, delta.headTrimCount, oldSize);
		const int preservedCount = qBound(0, oldSize - headTrimCount, newSize);
		if (delta.headLineMutated)
			appendRange(0, 1);
		if (delta.tailLineMutated && preservedCount > 0)
			appendRange(preservedCount - 1, preservedCount);
		appendRange(preservedCount, newSize);
		break;
	}
	case NativeRenderCacheDeltaKind::RuntimeLineRestitch:
		if (newSize > 0)
		{
			const int changedIndex = qBound(0, delta.stablePrefixCount, newSize - 1);
			appendRange(changedIndex, changedIndex + 1);
		}
		break;
	case NativeRenderCacheDeltaKind::RuntimeRangeRestitch:
	{
		const int headTrimCount       = qBound(0, delta.headTrimCount, oldSize);
		const int postTrimOldSize     = oldSize - headTrimCount;
		const int replaceFirst        = qBound(0, delta.replaceFirstLine, postTrimOldSize);
		const int boundedReplaceFirst = qBound(0, replaceFirst, newSize);
		const int insertCount         = qBound(0, delta.insertedLineCount, newSize - boundedReplaceFirst);
		if (delta.headLineMutated)
			appendRange(0, 1);
		appendRange(boundedReplaceFirst, boundedReplaceFirst + insertCount);
		break;
	}
	case NativeRenderCacheDeltaKind::Unknown:
		break;
	}

	mergeNativeLayoutRanges(ranges);
	return ranges;
}

void WorldView::mergeNativeLayoutRanges(QVector<QPair<int, int>> &ranges)
{
	if (ranges.size() < 2)
		return;
	std::ranges::sort(ranges, {}, &QPair<int, int>::first);
	const int rangeCount = sizeToInt(ranges.size());
	int       writeIndex = 0;
	for (int readIndex = 1; readIndex < rangeCount; ++readIndex)
	{
		QPair<int, int>       &current = ranges[writeIndex];
		const QPair<int, int> &next    = ranges.at(readIndex);
		if (next.first <= current.second)
		{
			current.second = qMax(current.second, next.second);
			continue;
		}
		++writeIndex;
		if (writeIndex != readIndex)
			ranges[writeIndex] = next;
	}
	ranges.resize(writeIndex + 1);
}

bool WorldView::replaceNativeLayoutTopology(const int first, const int removeCount, const int insertCount,
                                            const int defaultVisualRows) const
{
	if (m_nativeLayoutSlots.size() != m_nativeLayoutHeightIndex.size())
		return false;

	const int                             oldSize       = sizeToInt(m_nativeLayoutSlots.size());
	const int                             boundedFirst  = qBound(0, first, oldSize);
	const int                             boundedRemove = qBound(0, removeCount, oldSize - boundedFirst);
	const int                             boundedInsert = qMax(0, insertCount);
	const int                             expectedSize  = oldSize - boundedRemove + boundedInsert;
	const NativeLayoutTopologyReplacement replacement{boundedFirst, boundedRemove, boundedInsert,
	                                                  expectedSize, defaultVisualRows};
	m_nativeLayoutSlots.replace({replacement.first, replacement.removeCount, replacement.insertCount},
	                            NativeLayoutSlot{});
	m_nativeLayoutHeightIndex.replace(replacement);
	return sizeToInt(m_nativeLayoutSlots.size()) == expectedSize &&
	       sizeToInt(m_nativeLayoutHeightIndex.size()) == expectedSize;
}

bool WorldView::advanceNativeLayoutTopologyForDelta(const NativeRenderCacheDelta &delta) const
{
	if (!m_nativeLayoutCacheValid || delta.kind == NativeRenderCacheDeltaKind::Unknown ||
	    delta.kind == NativeRenderCacheDeltaKind::FullReset || delta.oldLineCount < 0 ||
	    delta.newLineCount < 0 || delta.revision == 0 ||
	    delta.revision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
	{
		return false;
	}

	if (delta.fromRevision != m_nativeLayoutCachedRenderRevision ||
	    sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size()) != delta.newLineCount)
		return false;

	const int oldSize = delta.oldLineCount;
	const int newSize = delta.newLineCount;
	if (sizeToInt(m_nativeLayoutSlots.size()) != oldSize ||
	    sizeToInt(m_nativeLayoutHeightIndex.size()) != oldSize)
	{
		return false;
	}

	const int headTrimCount = delta.headTrimCount;
	switch (delta.kind)
	{
	case NativeRenderCacheDeltaKind::FullReset:
		return false;
	case NativeRenderCacheDeltaKind::TailAppend:
		if (newSize < oldSize)
			return false;
		break;
	case NativeRenderCacheDeltaKind::TailRemove:
		if (newSize > oldSize)
			return false;
		break;
	case NativeRenderCacheDeltaKind::HeadMutation:
		if (headTrimCount < 0 || headTrimCount > oldSize || oldSize - headTrimCount != newSize)
			return false;
		break;
	case NativeRenderCacheDeltaKind::HeadTrimTailAppend:
		if (headTrimCount <= 0 || headTrimCount > oldSize || newSize < oldSize - headTrimCount)
			return false;
		break;
	case NativeRenderCacheDeltaKind::RuntimeLineRestitch:
		if (oldSize != newSize || newSize <= 0)
			return false;
		break;
	case NativeRenderCacheDeltaKind::RuntimeRangeRestitch:
	{
		const int postTrimOldSize = oldSize - headTrimCount;
		if (headTrimCount < 0 || headTrimCount > oldSize || delta.replaceFirstLine < 0 ||
		    delta.replaceFirstLine > postTrimOldSize || delta.removedLineCount < 0 ||
		    delta.removedLineCount > postTrimOldSize - delta.replaceFirstLine ||
		    delta.insertedLineCount < 0 ||
		    postTrimOldSize - delta.removedLineCount + delta.insertedLineCount != newSize)
		{
			return false;
		}
		break;
	}
	case NativeRenderCacheDeltaKind::Unknown:
		return false;
	}

	auto dimensionsMatch = [this](const int expectedSize)
	{
		return sizeToInt(m_nativeLayoutSlots.size()) == expectedSize &&
		       sizeToInt(m_nativeLayoutHeightIndex.size()) == expectedSize;
	};
	auto replaceRange = [&](const int first, const int removeCount, const int insertCount)
	{
		const int oldExactPrefix = m_nativeLayoutExactPrefixCount;
		if (!replaceNativeLayoutTopology(first, removeCount, insertCount, 1))
			return false;

		const int removeLast = first + removeCount;
		if (first >= oldExactPrefix)
		{
			m_nativeLayoutExactPrefixCount = qBound(0, oldExactPrefix, sizeToInt(m_nativeLayoutSlots.size()));
		}
		else if (insertCount == 0 && removeLast <= oldExactPrefix)
		{
			m_nativeLayoutExactPrefixCount =
			    qBound(0, oldExactPrefix - removeCount, sizeToInt(m_nativeLayoutSlots.size()));
		}
		else
		{
			m_nativeLayoutExactPrefixCount = first;
		}
		return true;
	};
	auto dropHead = [&](const int count)
	{
		if (count <= 0)
			return;
		m_nativeLayoutSlots.remove(0, count);
		m_nativeLayoutHeightIndex.removeFront(count);
		m_nativeLayoutExactPrefixCount = qMax(0, m_nativeLayoutExactPrefixCount - count);
	};

	bool topologyAdvanced = true;
	switch (delta.kind)
	{
	case NativeRenderCacheDeltaKind::FullReset:
		return false;
	case NativeRenderCacheDeltaKind::TailAppend:
		topologyAdvanced = replaceRange(oldSize, 0, newSize - oldSize);
		break;
	case NativeRenderCacheDeltaKind::TailRemove:
		topologyAdvanced = replaceRange(newSize, oldSize - newSize, 0);
		break;
	case NativeRenderCacheDeltaKind::HeadMutation:
		dropHead(headTrimCount);
		break;
	case NativeRenderCacheDeltaKind::HeadTrimTailAppend:
	{
		dropHead(headTrimCount);
		const int preservedCount = oldSize - headTrimCount;
		topologyAdvanced         = replaceRange(preservedCount, 0, newSize - preservedCount);
		break;
	}
	case NativeRenderCacheDeltaKind::RuntimeLineRestitch:
		break;
	case NativeRenderCacheDeltaKind::RuntimeRangeRestitch:
		dropHead(headTrimCount);
		topologyAdvanced =
		    replaceRange(delta.replaceFirstLine, delta.removedLineCount, delta.insertedLineCount);
		break;
	case NativeRenderCacheDeltaKind::Unknown:
		return false;
	}
	if (!topologyAdvanced || !dimensionsMatch(newSize))
		return false;

	const QVector<QPair<int, int>> deltaDirtyRanges = nativeLayoutDirtyRangesForDelta(delta);
	for (const QPair<int, int> &range : deltaDirtyRanges)
	{
		for (int index = range.first; index < range.second; ++index)
		{
			m_nativeLayoutSlots[index] = NativeLayoutSlot{};
			if (index < m_nativeLayoutExactPrefixCount)
				m_nativeLayoutExactPrefixCount = index;
		}
	}

	refreshNativeLayoutMetadataRanges(m_nativeRenderModel->m_nativeRenderLineCache, deltaDirtyRanges,
	                                  m_nativeLayoutCachedWrapWidth, m_nativeLayoutCachedLocalWrapWidth,
	                                  m_nativeLayoutCachedFont, m_nativeLayoutCachedContentSalt);
	m_nativeLayoutCachedRenderRevision = delta.revision;
	return true;
}

bool WorldView::prepareNativeLayoutRangeState(const NativeOutputRenderLines &lines, const int wrapWidthPixels,
                                              const int localWrapWidthPixels, const int lineSpacingSetting,
                                              const QFont &layoutFont) const
{
	if (lines.isEmpty())
		return false;

	const NativeRowAdvance defaultLineAdvance = nativeRowAdvance(layoutFont, lineSpacingSetting);
	const quint64          styleKey           = nativeLayoutStyleKey();
	const bool             cacheWasValid      = m_nativeLayoutCacheValid;
	const bool             keyMatches =
	    cacheWasValid && m_nativeLayoutCachedWrapWidth == wrapWidthPixels &&
	    m_nativeLayoutCachedLocalWrapWidth == localWrapWidthPixels &&
	    m_nativeLayoutCachedLineSpacing == lineSpacingSetting && m_nativeLayoutCachedStyleKey == styleKey &&
	    m_nativeLayoutCachedFont == layoutFont && (m_nativeLayoutCachedRowAdvance == defaultLineAdvance);
	auto resetAllMetadata = [&]
	{
		m_nativeLayoutSlots.assign(lines.size(), NativeLayoutSlot{});
		m_nativeLayoutHeightIndex.assign(lines.size(), defaultLineAdvance);
		m_nativeLayoutExactPrefixCount = 0;
		const QVector<QPair<int, int>> allLines{
		    {0, sizeToInt(lines.size())}
        };
		refreshNativeLayoutMetadataRanges(lines, allLines, wrapWidthPixels, localWrapWidthPixels, layoutFont,
		                                  m_nativeLayoutCachedContentSalt);
	};

	if (!keyMatches)
	{
		commitNativeLayoutCacheState(wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting, styleKey,
		                             defaultLineAdvance, layoutFont);
		resetAllMetadata();
		clearCurrentNativeSplitTopHeadTrimAdjustment();
		return true;
	}

	if (nativeLayoutRangeStateReadyFor(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
	                                   layoutFont))
	{
		return true;
	}

	const QHash<quint64, NativeExactLayoutSlotSnapshot> exactSlots = captureNativeExactLayoutSlots();
	const bool                                          safeExactSnapshotReconciliation =
	    nativeExactLayoutSnapshotReconciliationIsSafe(lines, exactSlots);
	resetAllMetadata();
	if (!safeExactSnapshotReconciliation ||
	    m_nativeSplitTopHeadTrimCapturedRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
	{
		clearCurrentNativeSplitTopHeadTrimAdjustment();
	}
	if (safeExactSnapshotReconciliation)
	{
		restoreNativeExactLayoutSlots(lines, wrapWidthPixels, localWrapWidthPixels,
		                              m_nativeLayoutCachedContentSalt, exactSlots);
	}

	commitNativeLayoutCacheState(wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting, styleKey,
	                             defaultLineAdvance, layoutFont);
	return true;
}

bool WorldView::ensureNativeLayoutRange(const NativeOutputRenderLines &lines, int firstLine, int lastLine,
                                        const int wrapWidthPixels, const int localWrapWidthPixels,
                                        const int lineSpacingSetting, const QFont &layoutFont) const
{
	if (lines.isEmpty())
		return false;

	if (!nativeLayoutRangeStateReadyFor(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
	                                    layoutFont))
	{
		if (!prepareNativeLayoutRangeState(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
		                                   layoutFont))
			return false;
	}

	firstLine = qBound(0, firstLine, sizeToInt(lines.size()) - 1);
	lastLine  = qBound(firstLine, lastLine, sizeToInt(lines.size()) - 1);

	const NativeRowAdvance defaultLineAdvance = m_nativeLayoutCachedRowAdvance;
	const quint64          layoutContentSalt  = m_nativeLayoutCachedContentSalt;

	bool                   heightChanged = false;
	for (int i = firstLine; i <= lastLine; ++i)
	{
		const bool  hasPreviousSlot = i < sizeToInt(m_nativeLayoutSlots.size());
		const int   previousRows    = hasPreviousSlot ? m_nativeLayoutSlots.at(i).visualRows : 0;
		const uchar previousExact   = hasPreviousSlot ? m_nativeLayoutSlots.at(i).rowsExact : 0;
		const int   exactRows = ensureNativeLineLayout(lines, i, wrapWidthPixels, localWrapWidthPixels,
		                                               defaultLineAdvance, layoutFont, layoutContentSalt);
		if (i < sizeToInt(m_nativeLayoutSlots.size()))
			m_nativeLayoutSlots[i].runtimeLineKey = nativeRuntimeLineKey(lines.at(i));
		if (m_nativeLayoutHeightIndex.rowCountAt(i) != qMax(1, exactRows))
		{
			m_nativeLayoutHeightIndex.setRowCount(i, qMax(1, exactRows));
			heightChanged = true;
		}
		else if (previousRows != exactRows || (previousExact == 0 && previousRows <= 0))
		{
			heightChanged = true;
		}
	}
	refreshNativeLayoutExactPrefixFrom(firstLine);

	return heightChanged;
}

void WorldView::refreshNativeLayoutExactPrefixFrom(const int firstLine) const
{
	const int lineCount = sizeToInt(m_nativeLayoutSlots.size());
	if (lineCount <= 0)
	{
		m_nativeLayoutExactPrefixCount = 0;
		return;
	}

	int exactPrefix = qBound(0, m_nativeLayoutExactPrefixCount, lineCount);
	if (firstLine > exactPrefix)
	{
		m_nativeLayoutExactPrefixCount = exactPrefix;
		return;
	}

	exactPrefix = qBound(0, firstLine, lineCount);
	while (exactPrefix < lineCount && m_nativeLayoutSlots.at(exactPrefix).rowsExact != 0)
		++exactPrefix;
	m_nativeLayoutExactPrefixCount = exactPrefix;
}

WorldView::NativeSplitTopHeadTrimAdjustment
WorldView::nativeSplitTopHeadTrimAdjustmentForDelta(const NativeRenderCacheDelta &delta,
                                                    const NativeRowAdvance        defaultLineAdvance,
                                                    const quint64                 targetRevision) const
{
	const quint64 recordedRevision =
	    targetRevision != 0 ? targetRevision : m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	if (recordedRevision == 0 || delta.revision == 0 || delta.revision > recordedRevision ||
	    delta.headTrimCount <= 0)
	{
		return {};
	}

	const int oldSize       = qMax(0, delta.oldLineCount);
	const int headTrimCount = qBound(0, delta.headTrimCount, oldSize);
	if (headTrimCount <= 0 || sizeToInt(m_nativeLayoutSlots.size()) != oldSize)
		return {};

	qreal trimmedHeadDocY = -1.0;
	if (sizeToInt(m_nativeLayoutHeightIndex.size()) == oldSize &&
	    headTrimCount <= sizeToInt(m_nativeLayoutHeightIndex.size()))
	{
		trimmedHeadDocY = qMax<qreal>(0.0, nativeLayoutCumulativeHeightAt(headTrimCount));
	}
	else
	{
		const NativeRowAdvance oldLineAdvance = m_nativeLayoutCachedRowAdvance.hundredths > 0
		                                            ? m_nativeLayoutCachedRowAdvance
		                                            : defaultLineAdvance;
		qint64                 sumRows        = 0;
		bool                   haveExactRows  = true;
		for (int i = 0; i < headTrimCount; ++i)
		{
			const int visualRows = m_nativeLayoutSlots.at(i).visualRows;
			if (visualRows <= 0)
			{
				haveExactRows = false;
				break;
			}
			sumRows += visualRows;
		}
		if (haveExactRows)
			trimmedHeadDocY = oldLineAdvance.yForRows(sumRows);
	}

	if (trimmedHeadDocY < 0.0)
		return {};

	const int trimmedPixels = qMax(0, static_cast<int>(std::round(trimmedHeadDocY)));
	return {.valid = true, .revision = recordedRevision, .pixels = trimmedPixels, .lines = headTrimCount};
}

void WorldView::clearNativeSplitTopHeadTrimAdjustment() const
{
	m_nativeSplitTopHeadTrimPixelsRevision   = 0;
	m_nativeSplitTopHeadTrimPixels           = 0;
	m_nativeSplitTopHeadTrimLines            = 0;
	m_nativeSplitTopHeadTrimCapturedRevision = 0;
}

void WorldView::clearCurrentNativeSplitTopHeadTrimAdjustment() const
{
	if (m_nativeSplitTopHeadTrimPixelsRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
		return;
	clearNativeSplitTopHeadTrimAdjustment();
}

void WorldView::clearNativePrimaryViewportAnchor() const
{
	m_nativePrimaryViewportAnchor = {};
}

int WorldView::resolveNativePrimaryViewportAnchorIndex(const NativeOutputRenderLines &lines) const
{
	if (!m_nativePrimaryViewportAnchor.valid ||
	    m_nativePrimaryViewportAnchor.revision != m_nativeRenderModel->m_nativeRenderLineCacheRevision ||
	    lines.isEmpty() || m_nativeLayoutSlots.size() != lines.size())
	{
		return -1;
	}

	const int lineIndex = m_nativePrimaryViewportAnchor.lineIndex;
	if (lineIndex < 0 || lineIndex >= lines.size())
		return -1;

	const NativeOutputRenderLine &line           = lines.at(lineIndex);
	const quint64                 runtimeLineKey = m_nativeLayoutSlots.at(lineIndex).runtimeLineKey;
	if (m_nativePrimaryViewportAnchor.runtimeLineKey != 0 &&
	    runtimeLineKey == m_nativePrimaryViewportAnchor.runtimeLineKey)
	{
		return lineIndex;
	}
	if (m_nativePrimaryViewportAnchor.runtimeLineNumber > 0 &&
	    nativeRuntimeLineRangeContains(line, m_nativePrimaryViewportAnchor.runtimeLineNumber))
	{
		return lineIndex;
	}

	// The anchored source was removed. The delta transform already placed the
	// index at the nearest surviving mutation boundary, which becomes the new anchor.
	m_nativePrimaryViewportAnchor.runtimeLineKey    = runtimeLineKey;
	m_nativePrimaryViewportAnchor.runtimeLineNumber = line.firstRuntimeLineNumber;
	return lineIndex;
}

void WorldView::prepareNativePrimaryViewportAnchorLayout(const NativeOutputRenderLines &lines,

                                                         const int                      wrapWidthPixels,
                                                         const int                      localWrapWidthPixels,
                                                         const int                      lineSpacingSetting,
                                                         const QFont                   &layoutFont) const
{
	if (!m_nativePrimaryViewportAnchor.valid || m_nativePrimaryViewportAnchor.layoutPrepared)
		return;

	const int anchorLine = resolveNativePrimaryViewportAnchorIndex(lines);
	if (anchorLine < 0 || !nativeLayoutCacheReadyFor(lines, wrapWidthPixels, localWrapWidthPixels,
	                                                 lineSpacingSetting, layoutFont))
	{
		clearNativePrimaryViewportAnchor();
		return;
	}

	// Native painting prepares two lines above the visible range. Resolve the
	// anchor only after those same preceding heights are exact so the subsequent
	// paint cannot move the reviewed source line.
	static_cast<void>(ensureNativeLayoutRange(lines, qMax(0, anchorLine - 2), anchorLine, wrapWidthPixels,
	                                          localWrapWidthPixels, lineSpacingSetting, layoutFont));
	m_nativePrimaryViewportAnchor.layoutPrepared = true;
}

void WorldView::applyNativeSplitTopHeadTrimAdjustment(
    const NativeSplitTopHeadTrimAdjustment &adjustment) const
{
	if (!adjustment.valid)
		return;

	if (m_nativeSplitTopHeadTrimPixelsRevision == adjustment.revision)
	{
		m_nativeSplitTopHeadTrimPixels += adjustment.pixels;
		m_nativeSplitTopHeadTrimLines += adjustment.lines;
		return;
	}

	m_nativeSplitTopHeadTrimPixelsRevision = adjustment.revision;
	m_nativeSplitTopHeadTrimPixels         = adjustment.pixels;
	m_nativeSplitTopHeadTrimLines          = adjustment.lines;
}

int WorldView::ensureNativeLineLayout(const NativeOutputRenderLines &lines, const int index,
                                      const int wrapWidthPixels, const int localWrapWidthPixels,
                                      const NativeRowAdvance defaultLineAdvance, const QFont &layoutFont,
                                      const quint64 layoutContentSalt) const
{
	if (index < 0 || index >= sizeToInt(lines.size()))
		return 1;
	if (index >= sizeToInt(m_nativeLayoutSlots.size()))
		return 1;

	const NativeOutputRenderLine &line = lines.at(index);
	const bool    hasLocalContent    = (line.flags & (WorldRuntime::LineNote | WorldRuntime::LineInput)) != 0;
	const int     effectiveWrapWidth = hasLocalContent ? localWrapWidthPixels : wrapWidthPixels;
	const quint64 visualHash         = line.visualHash != 0 ? line.visualHash : nativeLineContentHash(line);
	const quint64 contentHash = nativeLayoutLineCacheHash(visualHash, effectiveWrapWidth, layoutContentSalt);
	const quint64 runtimeLineKey         = nativeRuntimeLineKey(line);
	NativeLayoutSlot               &slot = m_nativeLayoutSlots[index];
	const NativeExactLayoutCacheKey cacheKey{runtimeLineKey, contentHash};
	if (QTextLayout *const cachedLayout = m_nativeExactLayoutCache.object(cacheKey))
	{
		const int rowCount   = qMax(1, cachedLayout->lineCount());
		slot.runtimeLineKey  = runtimeLineKey;
		slot.lineContentHash = contentHash;
		slot.visualRows      = rowCount;
		slot.rowsExact       = 1;
		return rowCount;
	}

	if (line.text.isEmpty())
	{
		slot.runtimeLineKey  = runtimeLineKey;
		slot.lineContentHash = contentHash;
		slot.visualRows      = 1;
		slot.rowsExact       = 1;
		return 1;
	}

	QString layoutText = line.text;
	// QTextLayout does not reliably treat '\n' in raw line text as explicit
	// hard line breaks in all native-render paths. Convert to Unicode line
	// separators so pre-wrapped local output (echo/notes) always paints as
	// wrapped rows instead of clipped single rows.
	layoutText.replace(QLatin1Char('\n'), QChar::LineSeparator);
	auto layout = std::make_unique<QTextLayout>(layoutText, layoutFont);
	layout->setCacheEnabled(true);
	QTextOption option;
	option.setWrapMode(effectiveWrapWidth >= 1000000 ? QTextOption::NoWrap : QTextOption::WordWrap);
	layout->setTextOption(option);
	layout->setFormats(buildNativeFormatRanges(line, layoutFont));
	layout->beginLayout();
	int rowCount = 0;
	while (true)
	{
		QTextLine textLine = layout->createLine();
		if (!textLine.isValid())
			break;
		textLine.setLineWidth(static_cast<qreal>(effectiveWrapWidth));
		textLine.setPosition({0.0, defaultLineAdvance.yForRows(rowCount)});
		++rowCount;
	}
	layout->endLayout();
	rowCount = qMax(1, rowCount);

	slot.runtimeLineKey  = runtimeLineKey;
	slot.lineContentHash = contentHash;
	slot.visualRows      = rowCount;
	slot.rowsExact       = 1;
	m_nativeExactLayoutCache.insert(cacheKey, layout.release());
	++m_nativeLayoutRowMeasurements;
	return rowCount;
}

QHash<quint64, WorldView::NativeExactLayoutSlotSnapshot> WorldView::captureNativeExactLayoutSlots() const
{
	QHash<quint64, NativeExactLayoutSlotSnapshot> snapshots;
	if (m_nativeLayoutSlots.size() != m_nativeLayoutHeightIndex.size())
		return snapshots;

	++m_nativeExactLayoutSnapshotCaptures;
	const int lineCount = sizeToInt(m_nativeLayoutSlots.size());
	snapshots.reserve(lineCount);
	for (int i = 0; i < lineCount; ++i)
	{
		const NativeLayoutSlot &slot = m_nativeLayoutSlots.at(i);
		if (slot.runtimeLineKey == 0)
			continue;
		snapshots.insert(slot.runtimeLineKey, {.slot = slot, .originalIndex = i});
	}
	return snapshots;
}

bool WorldView::nativeExactLayoutSnapshotReconciliationIsSafe(
    const NativeOutputRenderLines &lines, const QHash<quint64, NativeExactLayoutSlotSnapshot> &snapshots)
{
	if (snapshots.isEmpty())
		return false;

	bool sawNewLine             = false;
	int  previousOriginalIndex  = -1;
	int  retainedExactLineCount = 0;
	for (const NativeOutputRenderLine &line : lines)
	{
		const auto snapshotIterator = snapshots.constFind(nativeRuntimeLineKey(line));
		if (snapshotIterator == snapshots.cend())
		{
			sawNewLine = true;
			continue;
		}
		if (sawNewLine ||
		    (previousOriginalIndex >= 0 && snapshotIterator->originalIndex != previousOriginalIndex + 1))
		{
			return false;
		}
		previousOriginalIndex = snapshotIterator->originalIndex;
		if (snapshotIterator->slot.rowsExact != 0 && snapshotIterator->slot.visualRows > 0)
			++retainedExactLineCount;
	}
	return retainedExactLineCount > 0;
}

void WorldView::restoreNativeExactLayoutSlots(
    const NativeOutputRenderLines &lines, const int wrapWidthPixels, const int localWrapWidthPixels,
    const quint64 layoutContentSalt, const QHash<quint64, NativeExactLayoutSlotSnapshot> &snapshots) const
{
	if (snapshots.isEmpty() || m_nativeLayoutSlots.size() != lines.size() ||
	    m_nativeLayoutHeightIndex.size() != lines.size())
	{
		return;
	}

	++m_nativeExactLayoutSnapshotRestores;
	bool      restoredExactSlot = false;
	const int lineCount         = sizeToInt(lines.size());
	for (int i = 0; i < lineCount; ++i)
	{
		const NativeOutputRenderLine &line             = lines.at(i);
		const quint64                 runtimeLineKey   = nativeRuntimeLineKey(line);
		const auto                    snapshotIterator = snapshots.constFind(runtimeLineKey);
		if (snapshotIterator == snapshots.cend())
			continue;

		const bool hasLocalContent = (line.flags & (WorldRuntime::LineNote | WorldRuntime::LineInput)) != 0;
		const int  effectiveWrapWidth = hasLocalContent ? localWrapWidthPixels : wrapWidthPixels;
		const quint64 visualHash      = line.visualHash != 0 ? line.visualHash : nativeLineContentHash(line);
		const quint64 contentHash =
		    nativeLayoutLineCacheHash(visualHash, effectiveWrapWidth, layoutContentSalt);
		const NativeExactLayoutSlotSnapshot &snapshot = *snapshotIterator;
		if (snapshot.slot.rowsExact == 0 || snapshot.slot.visualRows <= 0 ||
		    snapshot.slot.lineContentHash != contentHash)
			continue;

		NativeLayoutSlot restoredSlot = snapshot.slot;
		restoredSlot.runtimeLineKey   = runtimeLineKey;
		m_nativeLayoutSlots[i]        = restoredSlot;
		m_nativeLayoutHeightIndex.setRowCount(i, snapshot.slot.visualRows);
		restoredExactSlot = true;
	}
	if (restoredExactSlot)
		refreshNativeLayoutExactPrefixFrom(0);
}

void WorldView::ensureNativeLayoutCaches(const NativeOutputRenderLines &lines, const int wrapWidthPixels,
                                         const int localWrapWidthPixels, const int lineSpacingSetting,
                                         const QFont &layoutFont) const
{
	const NativeRowAdvance defaultLineAdvance = nativeRowAdvance(layoutFont, lineSpacingSetting);
	const quint64          styleKey           = nativeLayoutStyleKey();
	const bool             cacheWasValid      = m_nativeLayoutCacheValid;
	const bool             renderRevisionChanged =
	    cacheWasValid &&
	    m_nativeLayoutCachedRenderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	const bool wrapChanged      = cacheWasValid && m_nativeLayoutCachedWrapWidth != wrapWidthPixels;
	const bool localWrapChanged = cacheWasValid && m_nativeLayoutCachedLocalWrapWidth != localWrapWidthPixels;
	const bool lineSpacingChanged = cacheWasValid && m_nativeLayoutCachedLineSpacing != lineSpacingSetting;
	const bool fontChanged        = cacheWasValid && m_nativeLayoutCachedFont != layoutFont;
	const bool styleChanged       = cacheWasValid && m_nativeLayoutCachedStyleKey != styleKey;
	const bool lineAdvanceChanged = cacheWasValid && m_nativeLayoutCachedRowAdvance != defaultLineAdvance;

	const bool layoutCacheKeyChanged = !cacheWasValid || wrapChanged || lineSpacingChanged || fontChanged ||
	                                   styleChanged || lineAdvanceChanged;

	const bool cacheDimensionsMatch =
	    m_nativeLayoutHeightIndex.size() == lines.size() && m_nativeLayoutSlots.size() == lines.size();
	if (cacheWasValid && !layoutCacheKeyChanged && !localWrapChanged && !renderRevisionChanged &&
	    cacheDimensionsMatch)
	{
		return;
	}
	commitNativeLayoutCacheState(wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting, styleKey,
	                             defaultLineAdvance, layoutFont);
	auto runtimeLineKeyForLine = [](const NativeOutputRenderLine &line)
	{ return nativeRuntimeLineKey(line); };

	const quint64 layoutContentSalt       = m_nativeLayoutCachedContentSalt;
	auto          lineContentHashForWidth = [&](const NativeOutputRenderLine &line)
	{
		const bool hasLocalContent = (line.flags & (WorldRuntime::LineNote | WorldRuntime::LineInput)) != 0;
		const int  effectiveWrapWidth = hasLocalContent ? localWrapWidthPixels : wrapWidthPixels;
		const quint64 visualHash      = line.visualHash != 0 ? line.visualHash : nativeLineContentHash(line);
		return nativeLayoutLineCacheHash(visualHash, effectiveWrapWidth, layoutContentSalt);
	};

	auto resetLayoutLineCaches = [this](const qsizetype count)
	{
		m_nativeLayoutSlots.assign(count, NativeLayoutSlot{});
		m_nativeLayoutExactPrefixCount = 0;
	};

	QVector<QPair<int, int>> dirtyHeightRanges;
	QVector<QPair<int, int>> layoutInvalidationRanges;
	auto markHeightRangeDirty = [&dirtyHeightRanges](const int first, const int lastExclusive)
	{
		if (lastExclusive <= first)
			return;
		dirtyHeightRanges.push_back({first, lastExclusive});
	};

	auto invalidateLayoutSlots =
	    [this, &layoutInvalidationRanges, &markHeightRangeDirty](const int first, const int lastExclusive)
	{
		const int boundedFirst = qBound(0, first, sizeToInt(m_nativeLayoutSlots.size()));
		const int boundedLast  = qBound(boundedFirst, lastExclusive, sizeToInt(m_nativeLayoutSlots.size()));
		if (boundedLast <= boundedFirst)
			return;
		layoutInvalidationRanges.push_back({boundedFirst, boundedLast});
		markHeightRangeDirty(boundedFirst, boundedLast);
		if (boundedFirst < m_nativeLayoutExactPrefixCount)
			m_nativeLayoutExactPrefixCount = boundedFirst;
	};

	auto applyLayoutInvalidationRanges = [this, &dirtyHeightRanges, &layoutInvalidationRanges]
	{
		if (layoutInvalidationRanges.isEmpty())
			return;
		mergeNativeLayoutRanges(layoutInvalidationRanges);
		const int lineCount = sizeToInt(m_nativeLayoutSlots.size());
		for (const QPair<int, int> &range : layoutInvalidationRanges)
		{
			const int boundedFirst = qBound(0, range.first, lineCount);
			const int boundedLast  = qBound(boundedFirst, range.second, lineCount);
			if (boundedLast > boundedFirst)
				dirtyHeightRanges.push_back({boundedFirst, boundedLast});
		}
	};

	auto mergeDirtyHeightRanges = [&dirtyHeightRanges] { mergeNativeLayoutRanges(dirtyHeightRanges); };

	auto lineCanReuseCachedLayout = [this, &lines, &lineContentHashForWidth](const int i)
	{
		if (i < 0 || i >= sizeToInt(lines.size()) || i >= sizeToInt(m_nativeLayoutSlots.size()) ||
		    i >= sizeToInt(m_nativeLayoutHeightIndex.size()))
		{
			return false;
		}

		const NativeOutputRenderLine &line = lines.at(i);
		const NativeLayoutSlot       &slot = m_nativeLayoutSlots.at(i);
		if (slot.visualRows <= 0)
			return false;

		return slot.runtimeLineKey == nativeRuntimeLineKey(line) &&
		       slot.lineContentHash == lineContentHashForWidth(line);
	};

	auto reusableAlignedPrefix =
	    [this, &lines, &runtimeLineKeyForLine, &lineCanReuseCachedLayout](const int requestedPrefix)
	{
		const int lineCount      = sizeToInt(lines.size());
		const int prefixLimit    = qBound(0, requestedPrefix,
		                                  std::min({lineCount, sizeToInt(m_nativeLayoutSlots.size()),
		                                            sizeToInt(m_nativeLayoutHeightIndex.size())}));
		int       reusablePrefix = 0;
		while (reusablePrefix < prefixLimit)
		{
			if (m_nativeLayoutSlots.at(reusablePrefix).runtimeLineKey !=
			        runtimeLineKeyForLine(lines.at(reusablePrefix)) ||
			    !lineCanReuseCachedLayout(reusablePrefix))
			{
				break;
			}
			++reusablePrefix;
		}
		return reusablePrefix;
	};

	auto invalidateUnreusableAlignedRanges = [&](const int first, const int lastExclusive)
	{
		const int newSize = sizeToInt(lines.size());
		if (m_nativeLayoutSlots.size() != lines.size())
			m_nativeLayoutSlots.resize(lines.size());
		const int boundedFirst    = qBound(0, first, newSize);
		const int boundedLast     = qBound(boundedFirst, lastExclusive, newSize);
		int       dirtyStart      = -1;
		auto      flushDirtyRange = [&](const int end)
		{
			if (dirtyStart < 0)
				return;
			invalidateLayoutSlots(dirtyStart, end);
			dirtyStart = -1;
		};
		for (int i = boundedFirst; i < boundedLast; ++i)
		{
			const quint64 currentRuntimeKey = runtimeLineKeyForLine(lines.at(i));
			if (m_nativeLayoutSlots.at(i).runtimeLineKey != currentRuntimeKey)
				m_nativeLayoutSlots[i].runtimeLineKey = currentRuntimeKey;
			if (!lineCanReuseCachedLayout(i))
			{
				if (dirtyStart < 0)
					dirtyStart = i;
				continue;
			}
			flushDirtyRange(i);
		}
		flushDirtyRange(boundedLast);
	};

	auto dropLayoutHead = [&](const int requestedHeadTrimCount)
	{
		const int headTrimCount = qBound(0, requestedHeadTrimCount, sizeToInt(m_nativeLayoutSlots.size()));
		if (headTrimCount <= 0)
			return;

		m_nativeLayoutSlots.remove(0, headTrimCount);
		m_nativeLayoutHeightIndex.removeFront(headTrimCount);
		m_nativeLayoutExactPrefixCount = qMax(0, m_nativeLayoutExactPrefixCount - headTrimCount);
	};

	const bool layoutRangesMatch = [&]
	{
		if (renderRevisionChanged)
			return false;
		if (m_nativeLayoutSlots.size() != lines.size())
			return false;
		if (lines.isEmpty())
			return true;
		return m_nativeLayoutSlots.constFirst().runtimeLineKey == runtimeLineKeyForLine(lines.constFirst()) &&
		       m_nativeLayoutSlots.constLast().runtimeLineKey == runtimeLineKeyForLine(lines.constLast());
	}();
	if (layoutCacheKeyChanged)
	{
		if (const bool preserveLineLayouts = cacheWasValid && !fontChanged && !styleChanged;
		    preserveLineLayouts)
		{
			if (const bool lineCacheSizeChanged = m_nativeLayoutSlots.size() != lines.size();
			    lineCacheSizeChanged)
			{
				const int oldSize = sizeToInt(m_nativeLayoutSlots.size());
				m_nativeLayoutSlots.resize(lines.size());
				invalidateLayoutSlots(oldSize, sizeToInt(lines.size()));
			}
			else if (wrapChanged)
			{
				invalidateLayoutSlots(0, sizeToInt(lines.size()));
			}
		}
		else
		{
			resetLayoutLineCaches(lines.size());
		}
		m_nativeLayoutHeightIndex.assign(lines.size(), defaultLineAdvance);
		markHeightRangeDirty(0, sizeToInt(lines.size()));
		clearCurrentNativeSplitTopHeadTrimAdjustment();
		++m_nativeLayoutCacheResets;
	}
	else if (renderRevisionChanged || !layoutRangesMatch)
	{
		bool remappedFastPath = false;

		if (const bool oldDimensionsMatch = m_nativeLayoutSlots.size() == m_nativeLayoutHeightIndex.size();
		    oldDimensionsMatch && !m_nativeLayoutSlots.isEmpty() && !lines.isEmpty())
		{
			const int     oldSize = sizeToInt(m_nativeLayoutSlots.size());
			const int     newSize = sizeToInt(lines.size());

			const quint64 firstNewLineKey = runtimeLineKeyForLine(lines.constFirst());
			int           oldStartIndex   = -1;
			for (int i = 0; i < oldSize; ++i)
			{
				if (m_nativeLayoutSlots.at(i).runtimeLineKey == firstNewLineKey)
				{
					oldStartIndex = i;
					break;
				}
			}

			if (oldStartIndex >= 0)
			{
				int mappedCount = 0;
				while (mappedCount < newSize && oldStartIndex + mappedCount < oldSize &&
				       m_nativeLayoutSlots.at(oldStartIndex + mappedCount).runtimeLineKey ==
				           runtimeLineKeyForLine(lines.at(mappedCount)))
				{
					++mappedCount;
				}

				const bool oldSuffixFullyMapped = oldStartIndex + mappedCount == oldSize;
				if (const bool simpleRemap =
				        mappedCount > 0 && (oldSuffixFullyMapped || mappedCount == newSize);
				    simpleRemap)
				{
					const int oldExactPrefix      = qBound(0, m_nativeLayoutExactPrefixCount, oldSize);
					const int remappedExactPrefix = oldStartIndex < oldExactPrefix
					                                    ? qMin(mappedCount, oldExactPrefix - oldStartIndex)
					                                    : 0;
					if (oldStartIndex > 0)
						dropLayoutHead(oldStartIndex);

					m_nativeLayoutHeightIndex.resize(newSize);
					m_nativeLayoutSlots.resize(newSize);
					const int reusablePrefix = reusableAlignedPrefix(mappedCount);
					invalidateUnreusableAlignedRanges(reusablePrefix, newSize);
					m_nativeLayoutExactPrefixCount = qMin(remappedExactPrefix, reusablePrefix);

					remappedFastPath = true;
				}
			}
		}

		if (!remappedFastPath)
		{
			PagedIndexedRingBuffer<NativeLayoutSlot> oldSlots;
			NativeLayoutHeightIndex                  oldHeightIndex;
			oldSlots.swap(m_nativeLayoutSlots);
			oldHeightIndex.swap(m_nativeLayoutHeightIndex);

			const int newSize = sizeToInt(lines.size());
			m_nativeLayoutSlots.clear();
			m_nativeLayoutHeightIndex.assign(0, defaultLineAdvance);
			m_nativeLayoutSlots.reserve(lines.size());
			m_nativeLayoutHeightIndex.reserve(lines.size());

			const bool oldDimensionsStillMatch =
			    !oldSlots.isEmpty() && oldSlots.size() == oldHeightIndex.size();
			auto appendInvalidLine = [&](const quint64 newLineKey)
			{
				NativeLayoutSlot slot;
				slot.runtimeLineKey = newLineKey;
				m_nativeLayoutSlots.push_back(slot);
				m_nativeLayoutHeightIndex.append(1);
			};
			auto appendLineFromOld = [&](const int oldIndex)
			{
				m_nativeLayoutSlots.push_back(oldSlots[oldIndex]);
				m_nativeLayoutHeightIndex.append(oldHeightIndex.rowCountAt(oldIndex));
			};
			int       oldIndex = 0;
			const int oldSize  = sizeToInt(oldSlots.size());
			for (int newIndex = 0; newIndex < newSize; ++newIndex)
			{
				const quint64 newLineKey = runtimeLineKeyForLine(lines.at(newIndex));
				if (oldDimensionsStillMatch)
				{
					while (oldIndex < oldSize && oldSlots.at(oldIndex).runtimeLineKey != newLineKey)
						++oldIndex;
					if (oldIndex < oldSize)
					{
						appendLineFromOld(oldIndex);
						++oldIndex;
						continue;
					}
				}
				appendInvalidLine(newLineKey);
			}

			int  dirtyStart      = -1;
			int  exactPrefix     = 0;
			bool exactPrefixOpen = true;
			auto flushDirtyRange = [&](const int end)
			{
				if (dirtyStart < 0)
					return;
				markHeightRangeDirty(dirtyStart, end);
				dirtyStart = -1;
			};
			const int remappedSize = sizeToInt(lines.size());
			for (int i = 0; i < remappedSize; ++i)
			{
				const bool canReuse = lineCanReuseCachedLayout(i);
				if (exactPrefixOpen)
				{
					if (canReuse && m_nativeLayoutSlots.at(i).rowsExact != 0)
						++exactPrefix;
					else
						exactPrefixOpen = false;
				}
				if (!canReuse)
				{
					const quint64 currentRuntimeKey       = m_nativeLayoutSlots.at(i).runtimeLineKey;
					m_nativeLayoutSlots[i]                = NativeLayoutSlot{};
					m_nativeLayoutSlots[i].runtimeLineKey = currentRuntimeKey;
					if (dirtyStart < 0)
						dirtyStart = i;
					continue;
				}
				flushDirtyRange(i);
			}
			flushDirtyRange(remappedSize);
			m_nativeLayoutExactPrefixCount = exactPrefix;
		}
	}
	else
	{
		if (m_nativeLayoutSlots.size() != lines.size())
		{
			resetLayoutLineCaches(lines.size());
			m_nativeLayoutHeightIndex.assign(lines.size(), defaultLineAdvance);
			markHeightRangeDirty(0, sizeToInt(lines.size()));
		}
		if (m_nativeLayoutHeightIndex.size() != lines.size())
		{
			m_nativeLayoutHeightIndex.resize(lines.size());
			markHeightRangeDirty(0, sizeToInt(lines.size()));
		}
	}

	if (cacheWasValid && localWrapChanged)
	{
		invalidateLayoutSlots(0, sizeToInt(lines.size()));
		clearCurrentNativeSplitTopHeadTrimAdjustment();
	}

	if (m_nativeLayoutHeightIndex.size() != lines.size())
	{
		m_nativeLayoutHeightIndex.resize(lines.size());
		markHeightRangeDirty(0, sizeToInt(lines.size()));
	}

	applyLayoutInvalidationRanges();
	mergeDirtyHeightRanges();
	refreshNativeLayoutMetadataRanges(lines, dirtyHeightRanges, wrapWidthPixels, localWrapWidthPixels,
	                                  layoutFont, layoutContentSalt);
}

qreal WorldView::nativeLayoutCumulativeHeightAt(const int index) const
{
	return m_nativeLayoutHeightIndex.prefixHeightAt(index);
}

int WorldView::nativeLayoutLineAtY(const qreal y) const
{
	return m_nativeLayoutHeightIndex.lineAtY(y);
}

const QTextLayout *WorldView::nativeLayoutForLine(const int index) const
{
	if (index < 0 || index >= m_nativeLayoutSlots.size())
		return nullptr;
	const NativeLayoutSlot &slot = m_nativeLayoutSlots.at(index);
	if (slot.runtimeLineKey == 0)
		return nullptr;
	return m_nativeExactLayoutCache.object({slot.runtimeLineKey, slot.lineContentHash});
}

void WorldView::bumpNativeRenderLineCacheRevision(const NativeRenderCacheDeltaKind kind,
                                                  const int oldLineCount, const bool tailLineMutated,
                                                  const int headTrimCount, const int stablePrefixCount,
                                                  const bool headLineMutated,
                                                  const bool tailRuntimeSourcesUnchanged) const
{
	NativeRenderCacheDelta delta;
	delta.kind                        = kind;
	delta.oldLineCount                = qMax(0, oldLineCount);
	delta.newLineCount                = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
	delta.tailLineMutated             = tailLineMutated;
	delta.tailRuntimeSourcesUnchanged = tailRuntimeSourcesUnchanged;
	delta.headLineMutated             = headLineMutated;
	delta.headTrimCount               = qMax(0, headTrimCount);
	delta.stablePrefixCount           = qMax(0, stablePrefixCount);
	commitNativeRenderCacheDelta(delta);
}

void WorldView::bumpNativeRuntimeRangeRestitchRenderLineCacheRevision(
    const int oldLineCount, const bool tailLineMutated, const int headTrimCount, const int stablePrefixCount,
    const bool headLineMutated, const int replaceFirstLine, const int removedLineCount,
    const int insertedLineCount) const
{
	NativeRenderCacheDelta delta;
	delta.kind                     = NativeRenderCacheDeltaKind::RuntimeRangeRestitch;
	delta.oldLineCount             = qMax(0, oldLineCount);
	delta.newLineCount             = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
	delta.tailLineMutated          = tailLineMutated;
	delta.headLineMutated          = headLineMutated;
	delta.headTrimCount            = qBound(0, headTrimCount, delta.oldLineCount);
	delta.stablePrefixCount        = qMax(0, stablePrefixCount);
	const int postTrimOldLineCount = delta.oldLineCount - delta.headTrimCount;
	delta.replaceFirstLine         = qBound(0, replaceFirstLine, postTrimOldLineCount);
	delta.removedLineCount  = qBound(0, removedLineCount, postTrimOldLineCount - delta.replaceFirstLine);
	delta.insertedLineCount = qBound(0, insertedLineCount, delta.newLineCount);
	commitNativeRenderCacheDelta(delta);
}

void WorldView::commitNativeRenderCacheDelta(NativeRenderCacheDelta delta) const
{
	if (m_outputProjectionActive)
	{
		delta.fromRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		delta.revision     = ++m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		if (m_outputProjectionState && m_outputProjectionState->followsCompletedDeltas)
			transformNativeOutputSelectionStateForDelta(m_outputProjectionState->selection, delta);
		m_nativeRenderModel->m_nativeRenderCacheDelta = std::move(delta);
		return;
	}
	const quint64 previousRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	++m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	delta.fromRevision = previousRevision;
	delta.revision     = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	delta.textEdits    = std::move(m_nativeRenderModel->m_nativePendingRenderTextEdits);
	m_nativeRenderModel->m_nativePendingRenderTextEdits.clear();
	m_nativeRenderModel->m_nativeRenderCacheDelta = delta;
	++m_nativeRenderModel->transformationCount;
	consumeNativeRenderCacheDelta(delta);
	if (m_runtime && m_nativeRenderModel == m_runtime->m_outputRenderModel &&
	    m_runtime->m_outputRenderDeltaObserverCount > 0)
		emit m_runtime->outputRenderDeltaCommitted();
	m_nativeRenderModel->m_nativeRenderCacheDelta.textEdits.clear();
}

void WorldView::recordNativeRenderTextEdit(const int firstLine, QVector<QString> removedLines,
                                           QVector<QString> insertedLines) const
{
	if (m_outputProjectionActive || !QAccessible::isActive() || removedLines == insertedLines)
		return;
	QVector<NativeRenderCacheDelta::TextEdit> &edits = m_nativeRenderModel->m_nativePendingRenderTextEdits;
	if (!edits.isEmpty())
	{
		NativeRenderCacheDelta::TextEdit &last = edits.last();
		if (last.removedLines.isEmpty() && removedLines.isEmpty() &&
		    last.firstLine + last.insertedLines.size() == firstLine)
		{
			last.insertedLines.append(insertedLines);
			return;
		}
		if (last.firstLine == firstLine && last.removedLines.size() == 1 && last.insertedLines.size() == 1 &&
		    removedLines.size() == 1 && insertedLines.size() == 1 &&
		    last.insertedLines.constFirst() == removedLines.constFirst())
		{
			last.insertedLines = std::move(insertedLines);
			return;
		}
		if (last.firstLine == firstLine && last.insertedLines.isEmpty() && removedLines.isEmpty())
		{
			last.insertedLines = std::move(insertedLines);
			if (last.removedLines == last.insertedLines)
				edits.removeLast();
			return;
		}
	}
	edits.push_back({firstLine, std::move(removedLines), std::move(insertedLines)});
}

QVector<QString> WorldView::nativeRenderTextRange(const int firstLine, const int lineCount) const
{
	if (m_outputProjectionActive)
		return {};
	QVector<QString> result;
	if (!QAccessible::isActive() || lineCount <= 0)
		return result;
	const int available = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
	const int first     = qBound(0, firstLine, available);
	const int end       = qBound(first, first + lineCount, available);
	result.reserve(end - first);
	for (int line = first; line < end; ++line)
		result.push_back(std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(line).text);
	return result;
}

void WorldView::consumeNativeRenderCacheDelta(const NativeRenderCacheDelta &delta) const
{
	if (delta.revision == 0 || m_nativeConsumedRenderRevision == delta.revision)
		return;
	const quint64 previousRevision  = m_nativeConsumedRenderRevision;
	const bool    deltaIsContiguous = previousRevision == delta.fromRevision;
	Q_ASSERT_X(deltaIsContiguous, "WorldView::consumeNativeRenderCacheDelta",
	           "Every attached presentation must consume each shared render delta synchronously");
	if (!deltaIsContiguous)
	{
		m_nativeLayoutCacheValid    = false;
		m_nativeOutputScrollChanges = {};
	}
	else
		accumulateNativeOutputScrollChanges(delta);
	consumeAccessibleOutputTextDelta(delta);
	const bool layoutCacheWasValid           = m_nativeLayoutCacheValid && deltaIsContiguous;
	const bool canCarrySplitTopHeadTrim      = delta.kind != NativeRenderCacheDeltaKind::FullReset &&
	                                           delta.kind != NativeRenderCacheDeltaKind::Unknown &&
	                                           deltaIsContiguous;
	const bool carryPendingSplitTopHeadTrim  = layoutCacheWasValid && canCarrySplitTopHeadTrim &&
	                                           m_nativeSplitTopHeadTrimPixelsRevision == previousRevision &&
	                                           m_nativeSplitTopHeadTrimAdjustedRevision != previousRevision &&
	                                           m_nativeSplitTopHeadTrimPixels > 0 &&
	                                           m_nativeSplitTopHeadTrimLines > 0;
	const bool canCarryPrimaryViewportAnchor = deltaIsContiguous &&
	                                           delta.kind != NativeRenderCacheDeltaKind::FullReset &&
	                                           delta.kind != NativeRenderCacheDeltaKind::Unknown;
	QScrollBar *const             primaryScroll          = m_output ? m_output->verticalScrollBar() : nullptr;
	const NativeOutputScrollState primaryScrollState     = nativeOutputScrollState(m_output);
	const bool                    primaryScrollAvailable = primaryScroll && primaryScrollState.valid;
	const bool passiveObserverReview = m_runtimeObserver && !m_commandInteractionEnabled &&
	                                   !m_scrollbackSplitActive && primaryScrollAvailable &&
	                                   primaryScrollState.value < primaryScrollState.maximum;
	const bool splitReview           = m_scrollbackSplitActive && primaryScrollAvailable;
	bool       anchorPending =
	    m_nativePrimaryViewportAnchor.valid && m_nativePrimaryViewportAnchor.revision == previousRevision &&
	    primaryScrollAvailable && m_nativePrimaryViewportAnchor.sourceScroll == primaryScrollState.value;
	if (!anchorPending && m_nativePrimaryViewportAnchor.valid)
		clearNativePrimaryViewportAnchor();

	if (canCarryPrimaryViewportAnchor && (passiveObserverReview || splitReview) && primaryScrollAvailable)
	{
		if (!anchorPending && delta.oldLineCount > 0)
		{
			int firstVisibleLine = -1;
			if (layoutCacheWasValid && sizeToInt(m_nativeLayoutSlots.size()) == delta.oldLineCount &&
			    sizeToInt(m_nativeLayoutHeightIndex.size()) == delta.oldLineCount)
			{
				firstVisibleLine =
				    qBound(0, nativeLayoutLineAtY(static_cast<qreal>(primaryScrollState.value)),
					       delta.oldLineCount - 1);
			}
			if (m_nativePrimaryPaintState.valid &&
			    m_nativePrimaryPaintState.renderRevision == previousRevision &&
			    m_nativePrimaryPaintState.scrollY == primaryScrollState.value &&
			    !m_nativePrimaryPaintState.visibleLineIndexes.isEmpty())
			{
				firstVisibleLine = m_nativePrimaryPaintState.visibleLineIndexes.constFirst();
			}
			bool deltaAffectsViewportPrefix = false;
			switch (delta.kind)
			{
			case NativeRenderCacheDeltaKind::TailAppend:
			case NativeRenderCacheDeltaKind::TailRemove:
				deltaAffectsViewportPrefix = delta.headLineMutated;
				break;
			case NativeRenderCacheDeltaKind::HeadMutation:
			case NativeRenderCacheDeltaKind::HeadTrimTailAppend:
				deltaAffectsViewportPrefix = true;
				break;
			case NativeRenderCacheDeltaKind::RuntimeLineRestitch:
				deltaAffectsViewportPrefix =
				    firstVisibleLine >= 0 && delta.stablePrefixCount <= firstVisibleLine;
				break;
			case NativeRenderCacheDeltaKind::RuntimeRangeRestitch:
				deltaAffectsViewportPrefix =
				    delta.headTrimCount > 0 ||
				    (firstVisibleLine >= 0 && delta.replaceFirstLine <= firstVisibleLine);
				break;
			case NativeRenderCacheDeltaKind::FullReset:
			case NativeRenderCacheDeltaKind::Unknown:
				break;
			}

			if (deltaAffectsViewportPrefix && firstVisibleLine >= 0)
			{
				int     anchorLineIndex      = firstVisibleLine;
				quint64 anchorRuntimeLineKey = anchorLineIndex < m_nativeLayoutSlots.size()
				                                   ? m_nativeLayoutSlots.at(anchorLineIndex).runtimeLineKey
				                                   : 0;
				qint64  anchorRuntimeLineNumber{0};
				qreal   anchorViewportTop =
				    nativeLayoutCumulativeHeightAt(anchorLineIndex) - primaryScrollState.value;
				if (m_nativePrimaryPaintState.valid &&
				    m_nativePrimaryPaintState.renderRevision == previousRevision &&
				    m_nativePrimaryPaintState.scrollY == primaryScrollState.value &&
				    !m_nativePrimaryPaintState.visibleLineIndexes.isEmpty() &&
				    m_nativePrimaryPaintState.visibleLineIndexes.size() ==
				        m_nativePrimaryPaintState.visibleLineKeys.size() &&
				    m_nativePrimaryPaintState.visibleLineIndexes.size() ==
				        m_nativePrimaryPaintState.visibleFirstRuntimeLineNumbers.size() &&
				    m_nativePrimaryPaintState.visibleLineIndexes.size() ==
				        m_nativePrimaryPaintState.visibleLineTops.size())
				{
					anchorLineIndex      = m_nativePrimaryPaintState.visibleLineIndexes.constFirst();
					anchorRuntimeLineKey = m_nativePrimaryPaintState.visibleLineKeys.constFirst();
					anchorRuntimeLineNumber =
					    m_nativePrimaryPaintState.visibleFirstRuntimeLineNumbers.constFirst();
					anchorViewportTop = m_nativePrimaryPaintState.visibleLineTops.constFirst();
				}
				if (anchorLineIndex >= 0 && anchorLineIndex < delta.oldLineCount && anchorRuntimeLineKey != 0)
				{
					m_nativePrimaryViewportAnchor = {
					    .lineIndex         = anchorLineIndex,
					    .runtimeLineKey    = anchorRuntimeLineKey,
					    .runtimeLineNumber = anchorRuntimeLineNumber,
					    .viewportTop       = anchorViewportTop,
					    .revision          = previousRevision,
					    .sourceScroll      = primaryScrollState.value,
					    .layoutPrepared    = false,
					    .valid             = true,
					};
					anchorPending = true;
				}
			}
		}
		if (anchorPending)
		{
			NativeOutputPosition position{m_nativePrimaryViewportAnchor.lineIndex, 0};
			static_cast<void>(transformNativeOutputEndpointForDelta(position, delta));
			m_nativePrimaryViewportAnchor.lineIndex      = position.line;
			m_nativePrimaryViewportAnchor.revision       = delta.revision;
			m_nativePrimaryViewportAnchor.layoutPrepared = false;
		}
	}
	else
	{
		clearNativePrimaryViewportAnchor();
		anchorPending = false;
	}
	transformOutputFindCursorForNativeRenderDelta(delta);
	transformNativeOutputSelectionForNativeRenderDelta(delta);
	transformOutputKeyboardReview(delta);
	const NativeRowAdvance                 defaultLineAdvance = m_nativeLayoutCachedRowAdvance.hundredths > 0
	                                                                ? m_nativeLayoutCachedRowAdvance
	                                                                : NativeRowAdvance{100};
	const NativeSplitTopHeadTrimAdjustment headTrimAdjustment =
	    layoutCacheWasValid
	        ? nativeSplitTopHeadTrimAdjustmentForDelta(delta, defaultLineAdvance, delta.revision)
	        : NativeSplitTopHeadTrimAdjustment{};
	const bool layoutResetRequired = delta.kind == NativeRenderCacheDeltaKind::FullReset;
	const bool layoutTopologyAdvanced =
	    layoutCacheWasValid && !layoutResetRequired && advanceNativeLayoutTopologyForDelta(delta);

	if (delta.headTrimCount > 0)
		m_nativeSelectionPendingHeadTrimLines += delta.headTrimCount;
	if (layoutCacheWasValid && (layoutResetRequired || !layoutTopologyAdvanced))
		m_nativeLayoutCacheValid = false;
	if (anchorPending && layoutTopologyAdvanced &&
	    resolveNativePrimaryViewportAnchorIndex(m_nativeRenderModel->m_nativeRenderLineCache) < 0)
	{
		clearNativePrimaryViewportAnchor();
	}
	if (layoutTopologyAdvanced && carryPendingSplitTopHeadTrim)
	{
		m_nativeSplitTopHeadTrimPixelsRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		if (m_nativeSplitTopHeadTrimCapturedRevision == previousRevision)
			m_nativeSplitTopHeadTrimCapturedRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	}
	else
		clearNativeSplitTopHeadTrimAdjustment();
	if (layoutTopologyAdvanced && headTrimAdjustment.valid)
	{
		applyNativeSplitTopHeadTrimAdjustment(headTrimAdjustment);
		m_nativeSplitTopHeadTrimCapturedRevision = delta.revision;
	}
	m_nativeConsumedRenderRevision = delta.revision;
}

WorldView::NativeOutputEndpointDeltaTransform WorldView::transformNativeOutputEndpointForDelta(
    NativeOutputPosition &position, const NativeRenderCacheDelta &delta, const bool trackTailMutation)
{
	const bool                         tailLineMutated = trackTailMutation && delta.tailLineMutated;
	NativeOutputEndpointDeltaTransform result;
	auto                               applyHeadTrim = [&]
	{
		if (delta.headTrimCount <= 0)
			return;
		if (position.line < delta.headTrimCount)
		{
			position.line                   = 0;
			result.sourceResolutionRequired = true;
			return;
		}
		position.line -= delta.headTrimCount;
	};
	auto markMutatedBoundary = [&]
	{
		if ((delta.headLineMutated && position.line == 0) ||
		    (tailLineMutated && position.line == delta.newLineCount - 1))
		{
			result.sourceResolutionRequired = true;
		}
	};

	switch (delta.kind)
	{
	case NativeRenderCacheDeltaKind::TailAppend:
		if ((tailLineMutated && position.line == delta.oldLineCount - 1) ||
		    (delta.headLineMutated && position.line == 0))
		{
			result.sourceResolutionRequired = true;
		}
		break;
	case NativeRenderCacheDeltaKind::TailRemove:
		if (position.line >= delta.newLineCount)
		{
			position.line                   = qMax(0, delta.newLineCount - 1);
			result.sourceResolutionRequired = true;
		}
		else
			markMutatedBoundary();
		break;
	case NativeRenderCacheDeltaKind::HeadMutation:
	case NativeRenderCacheDeltaKind::HeadTrimTailAppend:
		applyHeadTrim();
		markMutatedBoundary();
		break;
	case NativeRenderCacheDeltaKind::RuntimeLineRestitch:
		if (position.line == delta.stablePrefixCount)
			result.sourceResolutionRequired = true;
		break;
	case NativeRenderCacheDeltaKind::RuntimeRangeRestitch:
	{
		applyHeadTrim();
		const int replaceEnd = delta.replaceFirstLine + delta.removedLineCount;
		if (position.line >= replaceEnd)
			position.line += delta.insertedLineCount - delta.removedLineCount;
		else if (position.line >= delta.replaceFirstLine)
		{
			position.line                   = qMax(0, delta.replaceFirstLine);
			result.sourceResolutionRequired = true;
		}
		markMutatedBoundary();
		break;
	}
	case NativeRenderCacheDeltaKind::FullReset:
	case NativeRenderCacheDeltaKind::Unknown:
		position.line                   = qBound(0, position.line, qMax(0, delta.newLineCount - 1));
		result.sourceResolutionRequired = true;
		break;
	}
	return result;
}

void WorldView::transformNativeOutputSelectionForNativeRenderDelta(const NativeRenderCacheDelta &delta) const
{
	transformNativeOutputSelectionStateForDelta(m_nativeOutputSelection, delta);
}

void WorldView::transformNativeOutputSelectionStateForDelta(NativeOutputSelectionState   &selection,
                                                            const NativeRenderCacheDelta &delta)
{
	if (!selection.hasSelection && !selection.dragging)
		return;

	if (selection.usesPendingOutputCoordinates || selection.renderRevision != delta.fromRevision)
	{
		// Coordinates from a pending projection may already include this delta and later ones.
		// Keep that hint until publication catches up, and resolve authoritative source anchors.
		selection.anchorSourceResolutionPending = true;
		selection.cursorSourceResolutionPending = true;
		selection.renderRevision                = delta.revision;
		return;
	}
	const NativeOutputEndpointDeltaTransform anchorTransform =
	    transformNativeOutputEndpointForDelta(selection.anchor, delta);
	const NativeOutputEndpointDeltaTransform cursorTransform =
	    transformNativeOutputEndpointForDelta(selection.cursor, delta);
	selection.anchorSourceResolutionPending =
	    selection.anchorSourceResolutionPending || anchorTransform.sourceResolutionRequired;
	selection.cursorSourceResolutionPending =
	    selection.cursorSourceResolutionPending || cursorTransform.sourceResolutionRequired;
	selection.start = selection.anchor;
	selection.end   = selection.cursor;
	if (selection.start.line > selection.end.line ||
	    (selection.start.line == selection.end.line && selection.start.column > selection.end.column))
	{
		qSwap(selection.start, selection.end);
	}
	selection.renderRevision = delta.revision;
}

void WorldView::transformOutputFindCursorForNativeRenderDelta(const NativeRenderCacheDelta &delta) const
{
	if (!m_outputFind)
		return;

	OutputFindState &state = *m_outputFind;
	state.exhausted        = false;
	if (!state.cursorValid)
		return;

	if (state.renderRevision != delta.fromRevision)
		state.cursorNeedsResolution = true;
	if (state.startSourcePosition.valid && state.endSourcePosition.valid)
		state.cursorNeedsResolution = true;
	NativeOutputPosition                     findEndpoint{state.currentLine, state.startColumn};
	const NativeOutputEndpointDeltaTransform findEndpointTransform =
	    transformNativeOutputEndpointForDelta(findEndpoint, delta);
	if (findEndpointTransform.sourceResolutionRequired)
		state.cursorNeedsResolution = true;

	auto setGap = [&state](const int firstLine, const int lastLineExclusive)
	{
		state.gapFirstLine          = qMax(0, firstLine);
		state.gapLastLineExclusive  = qMax(state.gapFirstLine, lastLineExclusive);
		state.gapStartColumn        = 0;
		state.gapEndColumn          = 0;
		state.gapHasColumns         = false;
		state.currentLine           = state.gapFirstLine;
		state.cursorRemoved         = true;
		state.cursorNeedsResolution = false;
	};
	auto transformGapForReplacement =
	    [&state](const int firstLine, const int removedLineCount, const int insertedLineCount)
	{
		if (removedLineCount == 0 && state.gapFirstLine == state.gapLastLineExclusive &&
		    firstLine == state.gapFirstLine)
		{
			return;
		}
		const int removedEnd = firstLine + removedLineCount;
		const int adjustment = insertedLineCount - removedLineCount;
		if (removedEnd < state.gapFirstLine || (removedEnd == state.gapFirstLine && removedLineCount > 0))
		{
			state.gapFirstLine += adjustment;
			state.gapLastLineExclusive += adjustment;
		}
		else if (firstLine > state.gapLastLineExclusive ||
		         (firstLine == state.gapLastLineExclusive &&
		          (removedLineCount > 0 || state.gapFirstLine < state.gapLastLineExclusive)))
		{
			return;
		}
		else
		{
			state.gapFirstLine = qMin(state.gapFirstLine, firstLine);
			state.gapLastLineExclusive =
			    qMax(firstLine + insertedLineCount, state.gapLastLineExclusive + adjustment);
			state.gapHasColumns = false;
			if (state.startSourcePosition.valid && state.endSourcePosition.valid)
				state.cursorNeedsResolution = true;
		}
		state.gapFirstLine         = qMax(0, state.gapFirstLine);
		state.gapLastLineExclusive = qMax(state.gapFirstLine, state.gapLastLineExclusive);
		state.currentLine          = state.gapFirstLine;
	};
	auto applyHeadTrim = [&state, &delta, &setGap, &transformGapForReplacement]
	{
		if (delta.headTrimCount <= 0)
			return true;
		if (state.cursorRemoved)
		{
			transformGapForReplacement(0, delta.headTrimCount, 0);
			return false;
		}
		if (state.currentLine < delta.headTrimCount)
		{
			setGap(0, 0);
			return false;
		}
		state.currentLine -= delta.headTrimCount;
		state.gapFirstLine = qMax(0, state.gapFirstLine - delta.headTrimCount);
		state.gapLastLineExclusive =
		    qMax(state.gapFirstLine, state.gapLastLineExclusive - delta.headTrimCount);
		return true;
	};
	auto rememberFallbackLine = [&state](const int line, const int lineCount)
	{
		state.gapFirstLine         = qBound(0, line, lineCount);
		state.gapLastLineExclusive = qBound(state.gapFirstLine, line + 1, lineCount);
		state.gapHasColumns        = false;
	};

	switch (delta.kind)
	{
	case NativeRenderCacheDeltaKind::TailAppend:
		if (state.cursorRemoved)
		{
			const bool appendedAtGap =
			    state.gapFirstLine == delta.oldLineCount && state.gapLastLineExclusive == delta.oldLineCount;
			transformGapForReplacement(delta.oldLineCount, 0, delta.newLineCount - delta.oldLineCount);
			if (appendedAtGap)
				state.cursorNeedsResolution = true;
		}
		else if ((delta.tailLineMutated && state.currentLine == delta.oldLineCount - 1) ||
		         (delta.headLineMutated && state.currentLine == 0))
		{
			state.cursorNeedsResolution = true;
			rememberFallbackLine(state.currentLine, delta.newLineCount);
		}
		break;
	case NativeRenderCacheDeltaKind::TailRemove:
		if (state.cursorRemoved)
			transformGapForReplacement(delta.newLineCount, delta.oldLineCount - delta.newLineCount, 0);
		else if (state.currentLine >= delta.newLineCount)
			setGap(delta.newLineCount, delta.newLineCount);
		else if ((delta.tailLineMutated && state.currentLine == delta.newLineCount - 1) ||
		         (delta.headLineMutated && state.currentLine == 0))
		{
			state.cursorNeedsResolution = true;
			rememberFallbackLine(state.currentLine, delta.newLineCount);
		}
		break;
	case NativeRenderCacheDeltaKind::HeadMutation:
		if (applyHeadTrim() && state.currentLine == 0)
		{
			state.cursorNeedsResolution = true;
			rememberFallbackLine(0, delta.newLineCount);
		}
		break;
	case NativeRenderCacheDeltaKind::HeadTrimTailAppend:
		applyHeadTrim();
		if (state.cursorRemoved)
		{
			transformGapForReplacement(qMax(0, delta.oldLineCount - delta.headTrimCount), 0,
			                           delta.newLineCount - delta.oldLineCount + delta.headTrimCount);
		}
		else if ((delta.headLineMutated && state.currentLine == 0) ||
		         (delta.tailLineMutated && state.currentLine == delta.newLineCount - 1))
		{
			state.cursorNeedsResolution = true;
			rememberFallbackLine(state.currentLine, delta.newLineCount);
		}
		break;
	case NativeRenderCacheDeltaKind::RuntimeLineRestitch:
		if (state.currentLine == delta.stablePrefixCount)
		{
			state.cursorNeedsResolution = true;
			rememberFallbackLine(state.currentLine, delta.newLineCount);
		}
		break;
	case NativeRenderCacheDeltaKind::RuntimeRangeRestitch:
		applyHeadTrim();
		if (state.cursorRemoved)
		{
			transformGapForReplacement(delta.replaceFirstLine, delta.removedLineCount,
			                           delta.insertedLineCount);
		}
		else
		{
			const int replaceEnd = delta.replaceFirstLine + delta.removedLineCount;
			if (state.currentLine < delta.replaceFirstLine)
			{
				if (delta.headLineMutated && state.currentLine == 0)
				{
					rememberFallbackLine(0, delta.newLineCount);
					state.cursorNeedsResolution = true;
				}
			}
			else if (state.currentLine >= replaceEnd)
			{
				state.currentLine += delta.insertedLineCount - delta.removedLineCount;
				state.gapFirstLine += delta.insertedLineCount - delta.removedLineCount;
				state.gapLastLineExclusive += delta.insertedLineCount - delta.removedLineCount;
			}
			else
			{
				state.currentLine           = delta.replaceFirstLine;
				state.cursorNeedsResolution = true;
				state.gapFirstLine          = delta.replaceFirstLine;
				state.gapLastLineExclusive  = delta.replaceFirstLine + delta.insertedLineCount;
			}
		}
		break;
	case NativeRenderCacheDeltaKind::FullReset:
	case NativeRenderCacheDeltaKind::Unknown:
		if (delta.newLineCount <= 0)
			setGap(0, 0);
		else
		{
			state.currentLine           = qBound(0, state.currentLine, delta.newLineCount);
			state.cursorNeedsResolution = true;
			state.gapFirstLine          = 0;
			state.gapLastLineExclusive  = delta.newLineCount;
			state.gapHasColumns         = false;
		}
		break;
	}

	state.renderRevision = delta.revision;
}

void WorldView::invalidateOutputFindCursor() const
{
	if (!m_outputFind)
		return;
	m_outputFind->cursorValid           = false;
	m_outputFind->cursorNeedsResolution = false;
	m_outputFind->cursorRemoved         = false;
	m_outputFind->exhausted             = false;
	m_outputFind->startColumn           = -1;
	m_outputFind->endColumn             = -1;
	m_outputFind->gapFirstLine          = 0;
	m_outputFind->gapLastLineExclusive  = 0;
	m_outputFind->gapStartColumn        = 0;
	m_outputFind->gapEndColumn          = 0;
	m_outputFind->gapHasColumns         = false;
	m_outputFind->lineIdentity          = {};
	m_outputFind->startSourcePosition   = {};
	m_outputFind->endSourcePosition     = {};
	m_outputFind->renderRevision        = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
}

void WorldView::markNativeRuntimeTailRestitchPending() const
{
	if (!m_runtime)
		return;

	m_nativeRenderModel->m_nativeRenderLineCacheSource      = NativeRenderCacheSource::RuntimeLive;
	m_nativeRenderModel->m_nativeRuntimeTailRestitchPending = true;
	requestNativeOutputTailRepaint();
}

void WorldView::markNativeRuntimeLineRestitchPending(const int runtimeLineIndex) const
{
	if (!m_runtime || runtimeLineIndex < 0)
		return;

	m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::RuntimeLive;
	if (m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex >= 0)
	{
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex =
		    qMin(m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex, runtimeLineIndex);
		if (m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive >= 0)
		{
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive = qMax(
			    m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive, runtimeLineIndex + 1);
		}
		return;
	}
	if (m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex < 0)
		m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex = runtimeLineIndex;
	else if (m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex != runtimeLineIndex)
	{
		const int previousRuntimeLineRestitchIndex = m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex;
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex =
		    m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex < 0
		        ? qMin(previousRuntimeLineRestitchIndex, runtimeLineIndex)
		        : qMin(m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex,
		               qMin(previousRuntimeLineRestitchIndex, runtimeLineIndex));
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive =
		    qMax(previousRuntimeLineRestitchIndex, runtimeLineIndex) + 1;
		m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex = -1;
	}
}

void WorldView::rebuildNativeRenderCacheFromLineEntries(
    const IndexedRingBuffer<WorldRuntime::LineEntry> &lines, const bool fromRuntimeSource) const
{
	removeNativePartialRenderLineOverlay();
	m_nativeRenderModel->m_nativeRuntimeTailRestitchPending     = false;
	m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex       = -1;
	m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex = -1;
	clearPendingNativeRuntimeStructuralEdits();
	const int              oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
	const QVector<QString> removedText  = nativeRenderTextRange(0, oldLineCount);
	m_nativeRenderModel->m_nativeRenderLineCache.clear();
	m_nativeRenderModel->m_nativeRenderLineCache.reserve(lines.size());
	m_nativeRenderModel->m_nativeRenderRuntimeIndexBase = 0;

	QDateTime                                          previousLineTime;
	QString                                            currentLineText;
	QVector<WorldRuntime::StyleSpan>                   currentLineSpans;
	QDateTime                                          currentLineFadeTimestamp;
	qint64                                             currentFirstRuntimeLine   = 0;
	qint64                                             currentLastRuntimeLine    = 0;
	qint64                                             currentFirstRuntimeIndex  = -1;
	int                                                currentSimplePrefixLength = 0;
	int                                                currentSimpleTextLength   = 0;
	QVector<WorldOutputRenderModel::RuntimeSourceSpan> currentCompositeRuntimeSources;
	int                                                currentLineFlags            = 0;
	bool                                               currentLogicalLineHasSource = false;
	const int                                          runtimeLineCount            = sizeToInt(lines.size());
	const WorldView *const reviewOwner = outputKeyboardReviewOwnerForRenderUpdate();
	const qint64 reviewSource = reviewOwner ? reviewOwner->m_outputKeyboardReview->source.lineNumber : 0;
	OutputKeyboardReviewSourceLocation rebuiltReviewSource;
	for (int runtimeIndex = 0; runtimeIndex < runtimeLineCount; ++runtimeIndex)
	{
		const WorldRuntime::LineEntry &entry = lines.at(runtimeIndex);
		if (!nativeOutputEntryVisible(entry, runtimeIndex))
			continue;
		QString                          displayText(entry.text);
		QVector<WorldRuntime::StyleSpan> displaySpans(entry.spans);
		buildDisplayLine(entry, previousLineTime, displayText, displaySpans);
		const int  renderStart  = sizeToInt(currentLineText.size());
		const int  prefixLength = qMax(0, sizeToInt(displayText.size()) - sizeToInt(entry.text.size()));
		const int  textLength   = sizeToInt(displayText.size()) - prefixLength;
		const bool firstSource  = !currentLogicalLineHasSource;
		if (reviewSource > 0 && entry.lineNumber == reviewSource)
		{
			rebuiltReviewSource = reviewOwner->outputKeyboardReviewSourceLocation(
			    sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size()),
			    {entry.lineNumber, renderStart, prefixLength, renderStart + prefixLength, textLength});
		}

		if (firstSource)
		{
			currentFirstRuntimeLine     = entry.lineNumber;
			currentLastRuntimeLine      = entry.lineNumber;
			currentFirstRuntimeIndex    = m_nativeRenderModel->m_nativeRenderRuntimeIndexBase + runtimeIndex;
			currentLineFlags            = entry.flags;
			currentSimplePrefixLength   = prefixLength;
			currentSimpleTextLength     = textLength;
			currentLogicalLineHasSource = true;
		}
		else
		{
			if (currentCompositeRuntimeSources.isEmpty())
			{
				currentCompositeRuntimeSources.push_back(
				    {currentFirstRuntimeLine, 0, currentSimplePrefixLength, currentSimplePrefixLength,
					 currentSimpleTextLength});
				currentSimplePrefixLength = 0;
				currentSimpleTextLength   = 0;
			}
			currentCompositeRuntimeSources.push_back(
			    {entry.lineNumber, renderStart, prefixLength, renderStart + prefixLength, textLength});
			currentLineFlags |= entry.flags;
			currentFirstRuntimeLine = qMin(currentFirstRuntimeLine, entry.lineNumber);
			currentLastRuntimeLine  = qMax(currentLastRuntimeLine, entry.lineNumber);
		}

		if (firstSource)
			currentLineText = std::move(displayText);
		else
			currentLineText += displayText;
		currentLineFadeTimestamp = entry.time;
		appendPositiveStyleSpans(currentLineSpans, displaySpans);

		if (entry.hardReturn)
		{
			NativeOutputRenderLine renderLine;
			renderLine.text                        = std::move(currentLineText);
			renderLine.spans                       = std::move(currentLineSpans);
			renderLine.fadeTimestamp               = currentLineFadeTimestamp;
			renderLine.firstRuntimeLineNumber      = currentFirstRuntimeLine;
			renderLine.lastRuntimeLineNumber       = currentLastRuntimeLine;
			renderLine.flags                       = currentLineFlags;
			renderLine.firstRuntimeLineIndex       = currentFirstRuntimeIndex;
			renderLine.simpleRuntimePrefixLength   = currentSimplePrefixLength;
			renderLine.simpleRuntimeTextLength     = currentSimpleTextLength;
			renderLine.compositeRuntimeSourceSpans = std::move(currentCompositeRuntimeSources);
			renderLine.visualHash                  = nativeLineContentHash(renderLine);
			renderLine.sourceRuntimeLineKey        = nativeRuntimeLineKey(renderLine);
			m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(renderLine));
			currentLineText.clear();
			currentLineSpans.clear();
			currentCompositeRuntimeSources.clear();
			currentLineFadeTimestamp    = {};
			currentFirstRuntimeLine     = 0;
			currentLastRuntimeLine      = 0;
			currentFirstRuntimeIndex    = -1;
			currentSimplePrefixLength   = 0;
			currentSimpleTextLength     = 0;
			currentLineFlags            = 0;
			currentLogicalLineHasSource = false;
		}
		previousLineTime = entry.time;
	}

	if (!currentLineText.isEmpty() && currentLogicalLineHasSource)
	{
		NativeOutputRenderLine renderLine;
		renderLine.text                        = std::move(currentLineText);
		renderLine.spans                       = std::move(currentLineSpans);
		renderLine.fadeTimestamp               = currentLineFadeTimestamp;
		renderLine.firstRuntimeLineNumber      = currentFirstRuntimeLine;
		renderLine.lastRuntimeLineNumber       = currentLastRuntimeLine;
		renderLine.flags                       = currentLineFlags;
		renderLine.firstRuntimeLineIndex       = currentFirstRuntimeIndex;
		renderLine.simpleRuntimePrefixLength   = currentSimplePrefixLength;
		renderLine.simpleRuntimeTextLength     = currentSimpleTextLength;
		renderLine.compositeRuntimeSourceSpans = std::move(currentCompositeRuntimeSources);
		renderLine.visualHash                  = nativeLineContentHash(renderLine);
		renderLine.sourceRuntimeLineKey        = nativeRuntimeLineKey(renderLine);
		m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(renderLine));
	}
	recordNativeRenderTextEdit(
	    0, removedText,
	    nativeRenderTextRange(0, sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size())));

	m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
	m_nativeRenderModel->m_nativeRenderLineCacheSource =
	    fromRuntimeSource ? NativeRenderCacheSource::RuntimeLive : NativeRenderCacheSource::Standalone;

	if (!fromRuntimeSource || lines.isEmpty())
	{
		m_nativeRenderModel->m_nativeCachedRuntimeCount                 = 0;
		m_nativeRenderModel->m_nativeCachedRuntimeFirstLineNumber       = 0;
		m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber        = 0;
		m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn        = true;
		m_nativeRenderModel->m_nativeCachedRuntimeLineNumbersContiguous = true;
		m_nativeRenderModel->m_nativeCachedRuntimeFirstEntry            = {};
		m_nativeRenderModel->m_nativeCachedRuntimeLastEntry             = {};
	}
	else
	{
		m_nativeRenderModel->m_nativeCachedRuntimeCount           = sizeToInt(lines.size());
		m_nativeRenderModel->m_nativeCachedRuntimeFirstLineNumber = lines.first().lineNumber;
		m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber  = lines.last().lineNumber;
		m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn  = lines.last().hardReturn;
		m_nativeRenderModel->m_nativeCachedRuntimeLineNumbersContiguous =
		    m_runtime ? m_runtime->outputLineNumbersContiguous() : runtimeLineNumbersAreContiguous(lines);
		m_nativeRenderModel->m_nativeCachedRuntimeFirstEntry = lines.first();
		m_nativeRenderModel->m_nativeCachedRuntimeLastEntry  = lines.last();
	}

	++m_nativeRenderCacheFullRebuilds;
	if (rebuiltReviewSource.row >= 0)
		reviewOwner->m_outputKeyboardReview->rebuiltSource = rebuiltReviewSource;
	bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::FullReset, oldLineCount);
}

const WorldView::NativeOutputRenderLines &
WorldView::nativeOutputRenderLines(const bool reconcileDuringRuntimeBatch) const
{
	if (m_runtimeOutputMutationBatchDepth > 0 && !reconcileDuringRuntimeBatch)
		return m_nativeRenderModel->m_nativeRenderLineCache;

	enum class RuntimeRebuildReason
	{
		CacheInvalid,
		RuntimeDisjoint,
		NonContiguousNoOverlap,
		RestitchFailure,
		AppendStartOutOfRange,
	};

	auto incrementRebuildReason = [this](const RuntimeRebuildReason reason)
	{
		switch (reason)
		{
		case RuntimeRebuildReason::CacheInvalid:
			++m_nativeRenderCacheRebuildReasonCacheInvalid;
			break;
		case RuntimeRebuildReason::RuntimeDisjoint:
			++m_nativeRenderCacheRebuildReasonRuntimeDisjoint;
			break;
		case RuntimeRebuildReason::NonContiguousNoOverlap:
			++m_nativeRenderCacheRebuildReasonNonContigNoOverlap;
			break;
		case RuntimeRebuildReason::RestitchFailure:
			++m_nativeRenderCacheRebuildReasonRestitchFailure;
			break;
		case RuntimeRebuildReason::AppendStartOutOfRange:
			++m_nativeRenderCacheRebuildReasonAppendIndex;
			break;
		}
	};

	auto clearRuntimeCache = [this]
	{
		const int              oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		const QVector<QString> removedText  = nativeRenderTextRange(0, oldLineCount);
		const bool             hadCacheState =
		    !m_nativeRenderModel->m_nativeRenderLineCache.isEmpty() ||
		    !m_nativeRenderModel->m_nativeRenderLineCacheValid ||
		    m_nativeRenderModel->m_nativeRenderLineCacheSource != NativeRenderCacheSource::RuntimeLive ||
		    m_nativeRenderModel->m_nativeCachedRuntimeCount != 0 ||
		    m_nativeRenderModel->m_nativeCachedRuntimeFirstLineNumber != 0 ||
		    m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber != 0 ||
		    !m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn ||
		    !m_nativeRenderModel->m_nativeCachedRuntimeLineNumbersContiguous;
		m_nativeRenderModel->m_nativeRenderLineCache.clear();
		recordNativeRenderTextEdit(0, removedText, {});
		m_nativeRenderModel->m_nativeRenderRuntimeIndexBase       = 0;
		m_nativeRenderModel->m_nativeRenderLineCacheValid         = true;
		m_nativeRenderModel->m_nativeRenderLineCacheSource        = NativeRenderCacheSource::RuntimeLive;
		m_nativeRenderModel->m_nativeCachedRuntimeCount           = 0;
		m_nativeRenderModel->m_nativeCachedRuntimeFirstLineNumber = 0;
		m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber  = 0;
		m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn  = true;
		m_nativeRenderModel->m_nativeCachedRuntimeLineNumbersContiguous = true;
		m_nativeRenderModel->m_nativeCachedRuntimeFirstEntry            = {};
		m_nativeRenderModel->m_nativeCachedRuntimeLastEntry             = {};
		m_nativeRenderModel->m_nativeRuntimeTailRestitchPending         = false;
		m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex           = -1;
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex     = -1;
		clearPendingNativeRuntimeStructuralEdits();
		if (hadCacheState)
			bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::FullReset, oldLineCount);
	};

	auto fullRebuildFromStandalone = [this]
	{
		recordNativeAppendDiagnostic(NativeAppendDiagnosticKind::FullRebuild, 0,
		                             sizeToInt(m_nativeStandaloneOutputLines.size()));
		rebuildNativeRenderCacheFromLineEntries(m_nativeStandaloneOutputLines, false);
	};

	auto fullRebuildFromRuntime = [this](const auto &runtimeLines)
	{
		m_nativeRenderModel->m_nativeRuntimeTailRestitchPending     = false;
		m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex       = -1;
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex = -1;
		clearPendingNativeRuntimeStructuralEdits();
		recordNativeAppendDiagnostic(NativeAppendDiagnosticKind::FullRebuild, 0,
		                             sizeToInt(runtimeLines.size()));
		rebuildNativeRenderCacheFromLineEntries(runtimeLines, true);
	};

	if (nativeRenderBaseCacheMatchesCurrentSource())
		return finalizeNativeOutputRenderLines();
	removeNativePartialRenderLineOverlay();

	if (!m_runtime)
	{
		if (!m_nativeRenderModel->m_nativeRenderLineCacheValid ||
		    m_nativeRenderModel->m_nativeRenderLineCacheSource != NativeRenderCacheSource::Standalone)
			fullRebuildFromStandalone();
		return finalizeNativeOutputRenderLines();
	}
	const auto &runtimeLines = m_runtime->lines();
	if (m_nativeRenderModel->m_nativeRenderLineCacheValid &&
	    m_nativeRenderModel->m_nativeRenderLineCacheSource == NativeRenderCacheSource::RuntimePinned)
	{
		// Recover from stale pinned state: if runtime lines exist but the pinned
		// cache is empty, rebuild from runtime so the native canvas cannot remain
		// gray indefinitely.
		if (m_nativeRenderModel->m_nativeRenderLineCache.isEmpty() && !runtimeLines.isEmpty())
			fullRebuildFromRuntime(runtimeLines);
		return finalizeNativeOutputRenderLines();
	}
	if (m_nativeRenderModel->m_nativeRenderLineCacheSource != NativeRenderCacheSource::RuntimeLive)
	{
		if (!runtimeLines.isEmpty())
		{
			fullRebuildFromRuntime(runtimeLines);
			return finalizeNativeOutputRenderLines();
		}
		const int              oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		const QVector<QString> removedText  = nativeRenderTextRange(0, oldLineCount);
		m_nativeRenderModel->m_nativeRenderLineCache.clear();
		recordNativeRenderTextEdit(0, removedText, {});
		if (oldLineCount > 0)
		{
			bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::FullReset, oldLineCount);
		}
		m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
		return finalizeNativeOutputRenderLines();
	}

	if (runtimeLines.isEmpty())
	{
		clearRuntimeCache();
		return finalizeNativeOutputRenderLines();
	}

	auto previousRenderableRuntimeIndex = [this, &runtimeLines](const int beforeIndex)
	{
		const int startIndex = qMin(beforeIndex - 1, sizeToInt(runtimeLines.size()) - 1);
		for (int i = startIndex; i >= 0; --i)
		{
			if (nativeOutputEntryVisible(runtimeLines.at(i), i))
				return i;
		}
		return -1;
	};

	auto nextRenderableRuntimeIndex = [this, &runtimeLines](const int fromIndex)
	{
		const int startIndex = qBound(0, fromIndex, sizeToInt(runtimeLines.size()));
		for (int i = startIndex; i < runtimeLines.size(); ++i)
		{
			if (nativeOutputEntryVisible(runtimeLines.at(i), i))
				return i;
		}
		return -1;
	};

	auto renderIndexForRuntimeLineNumberNear = [this, &runtimeLines](const qint64 runtimeLineNumber,
	                                                                 const int    runtimeIndex,
	                                                                 const bool   searchFromTail)
	{
		const int renderLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		if (runtimeLineNumber <= 0 || renderLineCount <= 0 || runtimeLines.isEmpty())
			return -1;

		constexpr int kLocalRenderLookupRadius = 96;
		const int     boundedRuntimeIndex      = qBound(0, runtimeIndex, sizeToInt(runtimeLines.size()) - 1);
		const int     estimatedRenderIndex =
		    qBound(0,
			       sizeToInt((static_cast<qint64>(boundedRuntimeIndex) * renderLineCount) /
			                 qMax<qint64>(1, runtimeLines.size())),
			       renderLineCount - 1);

		auto findInRange =
		    [this, runtimeLineNumber](const int firstIndex, const int lastIndex, const bool reverse)
		{
			if (firstIndex > lastIndex)
				return -1;
			if (reverse)
			{
				for (int renderIndex = lastIndex; renderIndex >= firstIndex; --renderIndex)
				{
					if (nativeRuntimeLineRangeContains(
					        std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(renderIndex),
					        runtimeLineNumber))
					{
						return renderIndex;
					}
				}
				return -1;
			}
			for (int renderIndex = firstIndex; renderIndex <= lastIndex; ++renderIndex)
			{
				if (nativeRuntimeLineRangeContains(
				        std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(renderIndex),
				        runtimeLineNumber))
				{
					return renderIndex;
				}
			}
			return -1;
		};

		const int localFirst = qMax(0, estimatedRenderIndex - kLocalRenderLookupRadius);
		const int localLast  = qMin(renderLineCount - 1, estimatedRenderIndex + kLocalRenderLookupRadius);
		if (const int renderIndex = findInRange(localFirst, localLast, searchFromTail); renderIndex >= 0)
			return renderIndex;

		const int tailFirst = qMax(0, renderLineCount - kLocalRenderLookupRadius);
		return findInRange(tailFirst, renderLineCount - 1, true);
	};

	auto logicalRenderLineStartIndex =
	    [&runtimeLines, &previousRenderableRuntimeIndex](const int runtimeIndex)
	{
		int startIndex = runtimeIndex;
		for (;;)
		{
			const int previousIndex = previousRenderableRuntimeIndex(startIndex);
			if (previousIndex < 0 || runtimeLines.at(previousIndex).hardReturn)
				return startIndex;
			startIndex = previousIndex;
		}
	};

	auto renderLineMaxRuntimeIndexBefore =
	    [&runtimeLines](const NativeOutputRenderLine &line, const int beforeIndex)
	{
		auto runtimeIndexForLineNumberBefore = [&runtimeLines, beforeIndex](const qint64 lineNumber)
		{
			return findRuntimeLineIndexByNumberNear(
			    runtimeLines, lineNumber, qMin(beforeIndex - 1, sizeToInt(runtimeLines.size()) - 1), true);
		};

		const QVector<qint64> sourceRuntimeLineNumbers = nativeRuntimeLineNumbers(line);
		if (sourceRuntimeLineNumbers.size() <= 1)
		{
			if (line.lastRuntimeLineNumber <= 0)
				return -1;
			const int lastRuntimeIndex = runtimeIndexForLineNumberBefore(line.lastRuntimeLineNumber);
			if (lastRuntimeIndex < 0)
				return -1;
			if (line.firstRuntimeLineNumber > 0 &&
			    line.firstRuntimeLineNumber != line.lastRuntimeLineNumber &&
			    runtimeIndexForLineNumberBefore(line.firstRuntimeLineNumber) < 0)
			{
				return -1;
			}
			return lastRuntimeIndex;
		}

		int maxRuntimeIndex = -1;
		for (const qint64 lineNumber : sourceRuntimeLineNumbers)
		{
			const int runtimeIndex = runtimeIndexForLineNumberBefore(lineNumber);
			if (runtimeIndex < 0)
				return -1;
			maxRuntimeIndex = qMax(maxRuntimeIndex, runtimeIndex);
		}
		return maxRuntimeIndex;
	};

	auto appendRuntimeRange =
	    [this, &runtimeLines, &previousRenderableRuntimeIndex](
	        const int startIndex, const bool suppressRevisionBump = false, bool *outCacheChanged = nullptr,
	        bool *outTailMutated = nullptr, int *outOldLineCount = nullptr, const int endExclusive = -1,
	        const NativeAppendDiagnosticKind diagnosticKind = NativeAppendDiagnosticKind::TailAppend)
	{
		if (outCacheChanged)
			*outCacheChanged = false;
		if (outTailMutated)
			*outTailMutated = false;
		if (outOldLineCount)
			*outOldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		if (startIndex < 0 || startIndex >= runtimeLines.size())
			return;
		const int rangeEnd = endExclusive < 0
		                         ? sizeToInt(runtimeLines.size())
		                         : qBound(startIndex, endExclusive, sizeToInt(runtimeLines.size()));
		if (startIndex >= rangeEnd)
			return;

		const int              oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		const QVector<QString> previousTailText =
		    oldLineCount > 0 ? nativeRenderTextRange(oldLineCount - 1, 1) : QVector<QString>();
		bool      cacheChanged                      = false;
		bool      tailMutated                       = false;
		int       pendingMutatedRenderLineHashIndex = -1;
		QDateTime previousLineTime;
		if (const int previousIndex = previousRenderableRuntimeIndex(startIndex); previousIndex >= 0)
		{
			const WorldRuntime::LineEntry &previousEntry             = runtimeLines.at(previousIndex);
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = previousEntry.hardReturn;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = previousEntry;
			previousLineTime                                         = runtimeLines.at(previousIndex).time;
		}
		else
		{
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = true;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = {};
		}

		const WorldView *const reviewOwner = outputKeyboardReviewOwnerForRenderUpdate();
		const qint64 reviewSource = reviewOwner ? reviewOwner->m_outputKeyboardReview->source.lineNumber : 0;
		OutputKeyboardReviewSourceLocation rebuiltReviewSource;
		for (int i = startIndex; i < rangeEnd; ++i)
		{
			const WorldRuntime::LineEntry &entry = runtimeLines.at(i);
			if (!nativeOutputEntryVisible(entry, i))
				continue;

			QString                          displayText(entry.text);
			QVector<WorldRuntime::StyleSpan> displaySpans(entry.spans);
			buildDisplayLine(entry, previousLineTime, displayText, displaySpans);
			const int prefixLength = qMax(0, sizeToInt(displayText.size()) - sizeToInt(entry.text.size()));
			const int textLength   = sizeToInt(displayText.size()) - prefixLength;
			int       renderStart  = 0;

			if (!m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn &&
			    !m_nativeRenderModel->m_nativeRenderLineCache.isEmpty())
			{
				NativeOutputRenderLine &line = m_nativeRenderModel->m_nativeRenderLineCache.last();
				tailMutated                  = true;
				renderStart                  = sizeToInt(line.text.size());
				line.text += displayText;
				line.fadeTimestamp = entry.time;
				extendNativeRuntimeLineRange(line, entry.lineNumber,
				                             m_nativeRenderModel->m_nativeRenderRuntimeIndexBase + i,
				                             renderStart, prefixLength, textLength);
				line.flags |= entry.flags;
				cacheChanged = true;
				if (!displaySpans.isEmpty())
					appendPositiveStyleSpans(line.spans, displaySpans);
				pendingMutatedRenderLineHashIndex =
				    sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size()) - 1;
			}
			else
			{
				removeNonPositiveStyleSpans(displaySpans);
				NativeOutputRenderLine renderLine;
				renderLine.text                      = std::move(displayText);
				renderLine.spans                     = std::move(displaySpans);
				renderLine.fadeTimestamp             = entry.time;
				renderLine.firstRuntimeLineNumber    = entry.lineNumber;
				renderLine.lastRuntimeLineNumber     = entry.lineNumber;
				renderLine.flags                     = entry.flags;
				renderLine.simpleRuntimePrefixLength = prefixLength;
				renderLine.simpleRuntimeTextLength   = textLength;
				renderLine.visualHash                = nativeLineContentHash(renderLine);
				renderLine.sourceRuntimeLineKey      = nativeRuntimeLineKey(renderLine);
				renderLine.firstRuntimeLineIndex = m_nativeRenderModel->m_nativeRenderRuntimeIndexBase + i;
				m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(renderLine));
				cacheChanged = true;
			}

			if (reviewSource > 0 && entry.lineNumber == reviewSource)
			{
				rebuiltReviewSource = reviewOwner->outputKeyboardReviewSourceLocation(
				    sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size()) - 1,
				    {entry.lineNumber, renderStart, prefixLength, renderStart + prefixLength, textLength});
			}
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = entry.hardReturn;
			previousLineTime                                         = entry.time;
			if (entry.hardReturn && pendingMutatedRenderLineHashIndex >= 0 &&
			    pendingMutatedRenderLineHashIndex < m_nativeRenderModel->m_nativeRenderLineCache.size())
			{
				NativeOutputRenderLine &line =
				    m_nativeRenderModel->m_nativeRenderLineCache[pendingMutatedRenderLineHashIndex];
				line.visualHash                   = nativeLineContentHash(line);
				pendingMutatedRenderLineHashIndex = -1;
			}
		}
		if (pendingMutatedRenderLineHashIndex >= 0 &&
		    pendingMutatedRenderLineHashIndex < m_nativeRenderModel->m_nativeRenderLineCache.size())
		{
			NativeOutputRenderLine &line =
			    m_nativeRenderModel->m_nativeRenderLineCache[pendingMutatedRenderLineHashIndex];
			line.visualHash = nativeLineContentHash(line);
		}
		if (outCacheChanged)
			*outCacheChanged = cacheChanged;
		if (outTailMutated)
			*outTailMutated = tailMutated;
		if (outOldLineCount)
			*outOldLineCount = oldLineCount;
		if (cacheChanged)
		{
			const int firstChangedLine = tailMutated ? oldLineCount - 1 : oldLineCount;
			recordNativeRenderTextEdit(
			    qMax(0, firstChangedLine), tailMutated ? previousTailText : QVector<QString>(),
			    nativeRenderTextRange(qMax(0, firstChangedLine),
				                      sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size()) -
				                          qMax(0, firstChangedLine)));
			recordNativeAppendDiagnostic(diagnosticKind, startIndex, rangeEnd - startIndex);
			++m_nativeRenderCacheIncrementalUpdates;
			if (rebuiltReviewSource.row >= 0)
				reviewOwner->m_outputKeyboardReview->rebuiltSource = rebuiltReviewSource;
			if (!suppressRevisionBump)
			{
				bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::TailAppend, oldLineCount,
				                                  tailMutated, 0, 0, false, true);
			}
		}
	};

	auto restitchTrimmedHeadLogicalLineFromIndex =
	    [this, &runtimeLines, &nextRenderableRuntimeIndex](const int  requestedStartIndex,
		                                                   const bool suppressRevisionBump = false)
	{
		if (m_nativeRenderModel->m_nativeRenderLineCache.isEmpty())
			return true;

		const int startIndex = nextRenderableRuntimeIndex(requestedStartIndex);
		if (startIndex < 0 || startIndex >= runtimeLines.size())
			return false;

		const NativeOutputRenderLine &existingHead =
		    m_nativeRenderModel->m_nativeRenderLineCache.constFirst();
		const qint64 firstRetainedLineNumber = runtimeLines.at(startIndex).lineNumber;
		if (!nativeRuntimeLineRangeContains(existingHead, firstRetainedLineNumber))
			return m_nativeRenderModel->m_nativeRenderLineCache.effectiveIndex(0) >=
			       m_nativeRenderModel->m_nativeRenderRuntimeIndexBase;

		QString                                            rebuiltText;
		QVector<WorldRuntime::StyleSpan>                   rebuiltSpans;
		QDateTime                                          rebuiltFadeTimestamp;
		qint64                                             rebuiltFirstRuntime      = 0;
		qint64                                             rebuiltLastRuntime       = 0;
		qint64                                             rebuiltFirstRuntimeIndex = -1;
		QVector<qint64>                                    rebuiltSourceRuntimeLines;
		int                                                rebuiltSimplePrefixLength = 0;
		int                                                rebuiltSimpleTextLength   = 0;
		QVector<WorldOutputRenderModel::RuntimeSourceSpan> rebuiltCompositeRuntimeSources;
		int                                                rebuiltFlags = 0;
		bool                                               hasSource    = false;
		QDateTime                                          previousLineTime;
		const WorldView *const reviewOwner = outputKeyboardReviewOwnerForRenderUpdate();
		const qint64 reviewSource = reviewOwner ? reviewOwner->m_outputKeyboardReview->source.lineNumber : 0;
		OutputKeyboardReviewSourceLocation rebuiltReviewSource;

		for (int i = startIndex; i < runtimeLines.size(); ++i)
		{
			const WorldRuntime::LineEntry &entry = runtimeLines.at(i);
			if (!nativeOutputEntryVisible(entry, i))
				continue;
			QString                          displayText(entry.text);
			QVector<WorldRuntime::StyleSpan> displaySpans(entry.spans);
			buildDisplayLine(entry, previousLineTime, displayText, displaySpans);
			const int  renderStart  = sizeToInt(rebuiltText.size());
			const int  prefixLength = qMax(0, sizeToInt(displayText.size()) - sizeToInt(entry.text.size()));
			const int  textLength   = sizeToInt(displayText.size()) - prefixLength;
			const bool firstSource  = !hasSource;
			if (reviewSource > 0 && entry.lineNumber == reviewSource)
			{
				rebuiltReviewSource = reviewOwner->outputKeyboardReviewSourceLocation(
				    0, {entry.lineNumber, renderStart, prefixLength, renderStart + prefixLength, textLength});
			}

			if (firstSource)
			{
				rebuiltFirstRuntime       = entry.lineNumber;
				rebuiltLastRuntime        = entry.lineNumber;
				rebuiltFirstRuntimeIndex  = m_nativeRenderModel->m_nativeRenderRuntimeIndexBase + i;
				rebuiltFlags              = entry.flags;
				rebuiltSimplePrefixLength = prefixLength;
				rebuiltSimpleTextLength   = textLength;
				hasSource                 = true;
			}
			else
			{
				if (rebuiltCompositeRuntimeSources.isEmpty())
				{
					rebuiltCompositeRuntimeSources.push_back(
					    {rebuiltFirstRuntime, 0, rebuiltSimplePrefixLength, rebuiltSimplePrefixLength,
						 rebuiltSimpleTextLength});
					rebuiltSimplePrefixLength = 0;
					rebuiltSimpleTextLength   = 0;
				}
				rebuiltCompositeRuntimeSources.push_back(
				    {entry.lineNumber, renderStart, prefixLength, renderStart + prefixLength, textLength});
				rebuiltFlags |= entry.flags;
				rebuiltFirstRuntime = qMin(rebuiltFirstRuntime, entry.lineNumber);
				rebuiltLastRuntime  = qMax(rebuiltLastRuntime, entry.lineNumber);
			}
			rebuiltSourceRuntimeLines.push_back(entry.lineNumber);

			if (firstSource)
				rebuiltText = std::move(displayText);
			else
				rebuiltText += displayText;
			rebuiltFadeTimestamp = entry.time;
			appendPositiveStyleSpans(rebuiltSpans, displaySpans);

			if (entry.hardReturn)
			{
				break;
			}
			previousLineTime = entry.time;
		}

		if (!hasSource || rebuiltSourceRuntimeLines.isEmpty() ||
		    rebuiltSourceRuntimeLines.constFirst() != firstRetainedLineNumber)
			return false;

		const QVector<qint64> existingSourceRuntimeLines = nativeRuntimeLineNumbers(existingHead);
		const qsizetype       suffixStart = existingSourceRuntimeLines.indexOf(firstRetainedLineNumber);
		if (suffixStart < 0)
			return false;
		const QVector<qint64> expectedSourceRuntimeLines = existingSourceRuntimeLines.sliced(suffixStart);
		if (rebuiltSourceRuntimeLines != expectedSourceRuntimeLines)
			return false;
		NativeOutputRenderLine rebuiltLine;
		rebuiltLine.text                        = std::move(rebuiltText);
		rebuiltLine.spans                       = std::move(rebuiltSpans);
		rebuiltLine.fadeTimestamp               = rebuiltFadeTimestamp;
		rebuiltLine.firstRuntimeLineNumber      = rebuiltFirstRuntime;
		rebuiltLine.lastRuntimeLineNumber       = rebuiltLastRuntime;
		rebuiltLine.flags                       = rebuiltFlags;
		rebuiltLine.firstRuntimeLineIndex       = rebuiltFirstRuntimeIndex;
		rebuiltLine.simpleRuntimePrefixLength   = rebuiltSimplePrefixLength;
		rebuiltLine.simpleRuntimeTextLength     = rebuiltSimpleTextLength;
		rebuiltLine.compositeRuntimeSourceSpans = std::move(rebuiltCompositeRuntimeSources);
		rebuiltLine.visualHash                  = nativeLineContentHash(rebuiltLine);
		rebuiltLine.sourceRuntimeLineKey        = nativeRuntimeLineKey(rebuiltLine);
		const int              oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		const QVector<QString> removedText  = nativeRenderTextRange(0, 1);
		m_nativeRenderModel->m_nativeRenderLineCache.first() = std::move(rebuiltLine);
		recordNativeRenderTextEdit(0, removedText, nativeRenderTextRange(0, 1));
		if (rebuiltReviewSource.row >= 0)
			reviewOwner->m_outputKeyboardReview->rebuiltSource = rebuiltReviewSource;
		if (!suppressRevisionBump)
		{
			++m_nativeRenderCacheIncrementalUpdates;
			bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::HeadMutation, oldLineCount, false,
			                                  0, 0, true);
		}
		return true;
	};

	auto reconcileRemovedRuntimeHead =
	    [this, &runtimeLines, &nextRenderableRuntimeIndex, &restitchTrimmedHeadLogicalLineFromIndex](
	        const int removedHeadCount, bool &cacheTrimmed, bool &headLineRestitched, int &trimmedHeadCount)
	{
		if (removedHeadCount <= 0)
			return true;

		m_nativeRenderModel->m_nativeRenderRuntimeIndexBase += removedHeadCount;
		const int    firstRetainedRenderableIndex = nextRenderableRuntimeIndex(0);
		const qint64 firstRetainedLineNumber =
		    firstRetainedRenderableIndex >= 0 ? runtimeLines.at(firstRetainedRenderableIndex).lineNumber : 0;
		int dropCount = 0;
		while (dropCount < m_nativeRenderModel->m_nativeRenderLineCache.size())
		{
			const NativeOutputRenderLine &line =
			    std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(dropCount);
			if (m_nativeRenderModel->m_nativeRenderLineCache.effectiveIndex(dropCount) >=
			    m_nativeRenderModel->m_nativeRenderRuntimeIndexBase)
				break;
			if (firstRetainedLineNumber > 0 && nativeRuntimeLineRangeContains(line, firstRetainedLineNumber))
			{
				break;
			}
			++dropCount;
		}
		if (dropCount > 0)
		{
			const QVector<QString> removedText = nativeRenderTextRange(0, dropCount);
			m_nativeRenderModel->m_nativeRenderLineCache.remove(0, dropCount);
			recordNativeRenderTextEdit(0, removedText, {});
			++m_nativeRenderCacheTrimDrops;
			cacheTrimmed = true;
			trimmedHeadCount += dropCount;
		}
		if (firstRetainedRenderableIndex >= 0 && !m_nativeRenderModel->m_nativeRenderLineCache.isEmpty() &&
		    m_nativeRenderModel->m_nativeRenderLineCache.effectiveIndex(0) <
		        m_nativeRenderModel->m_nativeRenderRuntimeIndexBase)
		{
			if (!restitchTrimmedHeadLogicalLineFromIndex(firstRetainedRenderableIndex, true))
				return false;
			headLineRestitched = true;
		}
		return true;
	};

	if (!m_nativeRenderModel->m_nativeRenderLineCacheValid ||
	    m_nativeRenderModel->m_nativeRenderLineCacheSource != NativeRenderCacheSource::RuntimeLive)
	{
		incrementRebuildReason(RuntimeRebuildReason::CacheInvalid);
		fullRebuildFromRuntime(runtimeLines);
		return finalizeNativeOutputRenderLines();
	}

	const qint64 newFirstLineNumber   = runtimeLines.first().lineNumber;
	const qint64 newLastLineNumber    = runtimeLines.last().lineNumber;
	const qint64 oldFirstLineNumber   = m_nativeRenderModel->m_nativeCachedRuntimeFirstLineNumber;
	const qint64 oldLastLineNumber    = m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber;
	const bool   runtimeNowContiguous = m_runtime->outputLineNumbersContiguous();

	auto         finalizeRuntimeCacheMetadata =
	    [this, &runtimeLines, &newFirstLineNumber, &newLastLineNumber](const bool contiguous)
	{
		m_nativeRenderModel->m_nativeRenderLineCacheValid         = true;
		m_nativeRenderModel->m_nativeRenderLineCacheSource        = NativeRenderCacheSource::RuntimeLive;
		m_nativeRenderModel->m_nativeCachedRuntimeCount           = sizeToInt(runtimeLines.size());
		m_nativeRenderModel->m_nativeCachedRuntimeFirstLineNumber = newFirstLineNumber;
		m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber  = newLastLineNumber;
		m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn  = runtimeLines.last().hardReturn;
		m_nativeRenderModel->m_nativeCachedRuntimeLineNumbersContiguous = contiguous;
		m_nativeRenderModel->m_nativeCachedRuntimeFirstEntry            = runtimeLines.first();
		m_nativeRenderModel->m_nativeCachedRuntimeLastEntry             = runtimeLines.last();
		clearPendingNativeRuntimeStructuralEdits();
	};

	auto softRebuildFromRuntime = [this, &appendRuntimeRange, &clearRuntimeCache,
	                               &runtimeLines](const bool contiguous, auto &&finalizeMetadata,
	                                              const NativeAppendDiagnosticKind diagnosticKind)
	{
		m_nativeRenderModel->m_nativeRuntimeTailRestitchPending     = false;
		m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex       = -1;
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex = -1;
		clearPendingNativeRuntimeStructuralEdits();
		clearRuntimeCache();
		m_nativeRenderModel->m_nativeRenderLineCache.reserve(runtimeLines.size());
		appendRuntimeRange(0, false, nullptr, nullptr, nullptr, -1, diagnosticKind);
		finalizeMetadata(contiguous);
		++m_nativeRenderCacheSoftRebuilds;
	};

	auto promoteRuntimeLineRestitchToRange = [this](const int runtimeIndex)
	{
		if (runtimeIndex < 0)
			return;
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex =
		    m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex < 0
		        ? runtimeIndex
		        : qMin(m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex, runtimeIndex);
	};

	auto promoteRuntimeTailRestitchToRange =
	    [&runtimeLines, &promoteRuntimeLineRestitchToRange](const qint64 runtimeLineNumber)
	{
		const int runtimeIndex = findRuntimeLineIndexByNumberNear(runtimeLines, runtimeLineNumber,
		                                                          sizeToInt(runtimeLines.size()) - 1, true);
		if (runtimeIndex >= 0)
			promoteRuntimeLineRestitchToRange(runtimeIndex);
		else if (!runtimeLines.isEmpty())
			promoteRuntimeLineRestitchToRange(qMax(0, sizeToInt(runtimeLines.size()) - 2));
	};

	auto restitchPendingRuntimeTail = [&]() -> bool
	{
		if (!m_nativeRenderModel->m_nativeRuntimeTailRestitchPending)
			return true;
		m_nativeRenderModel->m_nativeRuntimeTailRestitchPending = false;

		if (!m_nativeRenderModel->m_nativeRenderLineCacheValid ||
		    m_nativeRenderModel->m_nativeRenderLineCacheSource != NativeRenderCacheSource::RuntimeLive ||
		    m_nativeRenderModel->m_nativeRenderLineCache.isEmpty() || oldLastLineNumber <= 0)
		{
			return true;
		}

		const qint64 tailFirstLineNumber =
		    m_nativeRenderModel->m_nativeRenderLineCache.constLast().firstRuntimeLineNumber;
		const int tailLookupHint = sizeToInt(runtimeLines.size()) - 1;
		const int tailStartIndex =
		    findRuntimeLineIndexByNumberNear(runtimeLines, tailFirstLineNumber, tailLookupHint, true);
		const int cachedLastIndex =
		    findRuntimeLineIndexByNumberNear(runtimeLines, oldLastLineNumber, tailLookupHint, true);
		if (tailStartIndex < 0 || cachedLastIndex < tailStartIndex || cachedLastIndex >= runtimeLines.size())
		{
			recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::TailIndexMiss,
			                                      qMax(0, tailStartIndex));
			promoteRuntimeTailRestitchToRange(tailFirstLineNumber);
			return false;
		}

		const int oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		recordNativeRenderTextEdit(oldLineCount - 1, nativeRenderTextRange(oldLineCount - 1, 1), {});
		m_nativeRenderModel->m_nativeRenderLineCache.removeLast();
		if (tailStartIndex > 0)
		{
			const WorldRuntime::LineEntry &previousEntry             = runtimeLines.at(tailStartIndex - 1);
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = previousEntry.hardReturn;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = previousEntry;
		}
		else
		{
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = true;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = {};
		}

		bool appendChanged     = false;
		bool appendTailMutated = false;
		appendRuntimeRange(tailStartIndex, true, &appendChanged, &appendTailMutated, nullptr,
		                   cachedLastIndex + 1, NativeAppendDiagnosticKind::TailRestitch);
		if (!appendChanged)
		{
			recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::TailAppendNoChange,
			                                      tailStartIndex);
			promoteRuntimeLineRestitchToRange(tailStartIndex);
			return false;
		}

		const WorldRuntime::LineEntry &cachedLastEntry           = runtimeLines.at(cachedLastIndex);
		m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = cachedLastEntry.hardReturn;
		m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = cachedLastEntry;
		bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::TailAppend, oldLineCount, true);
		return true;
	};

	bool runtimeRangeRestitchApplied = false;
	auto restitchPendingRuntimeRange = [&]() -> bool
	{
		const int requestedStartIndex = m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex;
		const int requestedEndIndexExclusive =
		    m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive;
		if (requestedStartIndex < 0)
			return true;
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex        = -1;
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive = -1;
		m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex              = -1;

		if (!m_nativeRenderModel->m_nativeRenderLineCacheValid ||
		    m_nativeRenderModel->m_nativeRenderLineCacheSource != NativeRenderCacheSource::RuntimeLive)
			return true;
		if (m_nativeRenderModel->m_nativeRenderLineCache.isEmpty())
		{
			recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::RangeEmpty,
			                                      requestedStartIndex);
			return false;
		}

		const int restitchStartIndex = qBound(0, requestedStartIndex, sizeToInt(runtimeLines.size()));
		if (restitchStartIndex >= runtimeLines.size())
			return false;

		const int oldLineCount       = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		bool      headLineRestitched = false;
		int       trimmedHeadCount   = 0;
		bool      cacheTrimmed       = false;
		if (!reconcileRemovedRuntimeHead(m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending,
		                                 cacheTrimmed, headLineRestitched, trimmedHeadCount))
		{
			recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::RangeHeadTrim,
			                                      restitchStartIndex);
			return false;
		}
		if (m_nativeRenderModel->m_nativeRenderLineCache.isEmpty())
		{
			recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::RangeEmpty,
			                                      restitchStartIndex);
			return false;
		}

		int       dropRenderIndex     = -1;
		int       rebuildStartIndex   = restitchStartIndex;
		const int nextRenderableIndex = nextRenderableRuntimeIndex(restitchStartIndex);
		if (nextRenderableIndex < 0)
		{
			dropRenderIndex   = 0;
			rebuildStartIndex = sizeToInt(runtimeLines.size());
			if (const int previousRuntimeIndex = previousRenderableRuntimeIndex(restitchStartIndex);
			    previousRuntimeIndex >= 0)
			{
				const WorldRuntime::LineEntry &previousEntry = runtimeLines.at(previousRuntimeIndex);
				const int                      previousRenderIndex =
				    renderIndexForRuntimeLineNumberNear(previousEntry.lineNumber, previousRuntimeIndex, true);
				if (previousRenderIndex < 0)
					return false;
				if (previousEntry.hardReturn)
				{
					dropRenderIndex = previousRenderIndex + 1;
				}
				else
				{
					dropRenderIndex   = previousRenderIndex;
					rebuildStartIndex = logicalRenderLineStartIndex(previousRuntimeIndex);
				}
			}

			const int postTrimOldLineCount = qMax(0, oldLineCount - trimmedHeadCount);
			dropRenderIndex =
			    qBound(0, dropRenderIndex, sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size()));
			if (dropRenderIndex < m_nativeRenderModel->m_nativeRenderLineCache.size())
			{
				const int removeCount =
				    sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size()) - dropRenderIndex;
				const QVector<QString> removedText = nativeRenderTextRange(dropRenderIndex, removeCount);
				m_nativeRenderModel->m_nativeRenderLineCache.remove(
				    dropRenderIndex, m_nativeRenderModel->m_nativeRenderLineCache.size() - dropRenderIndex);
				recordNativeRenderTextEdit(dropRenderIndex, removedText, {});
			}
			if (rebuildStartIndex < runtimeLines.size())
			{
				if (const int previousRuntimeIndex = previousRenderableRuntimeIndex(rebuildStartIndex);
				    previousRuntimeIndex >= 0)
				{
					m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn =
					    runtimeLines.at(previousRuntimeIndex).hardReturn;
					m_nativeRenderModel->m_nativeCachedRuntimeLastEntry =
					    runtimeLines.at(previousRuntimeIndex);
				}
				else
				{
					m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = true;
					m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = {};
				}
				appendRuntimeRange(rebuildStartIndex, true, nullptr, nullptr, nullptr, -1,
				                   NativeAppendDiagnosticKind::RangeRestitch);
			}

			const int newLineCount      = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
			const int replaceFirstLine  = qBound(0, dropRenderIndex, postTrimOldLineCount);
			const int removedLineCount  = postTrimOldLineCount - replaceFirstLine;
			const int insertedLineCount = qMax(0, newLineCount - replaceFirstLine);
			if (trimmedHeadCount > 0 || headLineRestitched || removedLineCount > 0 || insertedLineCount > 0)
			{
				bumpNativeRuntimeRangeRestitchRenderLineCacheRevision(
				    oldLineCount, true, trimmedHeadCount, headLineRestitched ? 0 : replaceFirstLine,
				    headLineRestitched, replaceFirstLine, removedLineCount, insertedLineCount);
			}
			runtimeRangeRestitchApplied = true;
			return true;
		}
		const bool searchRenderCacheFromTail = restitchStartIndex >= sizeToInt(runtimeLines.size()) / 2;
		const int  previousRuntimeIndex      = previousRenderableRuntimeIndex(nextRenderableIndex);
		if (previousRuntimeIndex >= 0)
		{
			const WorldRuntime::LineEntry &previousEntry       = runtimeLines.at(previousRuntimeIndex);
			const int                      previousRenderIndex = renderIndexForRuntimeLineNumberNear(
			    previousEntry.lineNumber, previousRuntimeIndex, searchRenderCacheFromTail);
			if (previousRenderIndex >= 0)
			{
				if (previousEntry.hardReturn)
				{
					dropRenderIndex   = previousRenderIndex + 1;
					rebuildStartIndex = nextRenderableIndex;
				}
				else
				{
					dropRenderIndex   = previousRenderIndex;
					rebuildStartIndex = logicalRenderLineStartIndex(previousRuntimeIndex);
				}
			}
		}
		if (dropRenderIndex < 0)
		{
			const int nextRenderIndex =
			    renderIndexForRuntimeLineNumberNear(runtimeLines.at(nextRenderableIndex).lineNumber,
				                                    nextRenderableIndex, searchRenderCacheFromTail);
			if (nextRenderIndex >= 0)
			{
				dropRenderIndex   = nextRenderIndex;
				rebuildStartIndex = nextRenderableIndex;
			}
			else
			{
				if (previousRuntimeIndex >= 0)
				{
					for (int renderIndex = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size()) - 1;
					     renderIndex >= 0; --renderIndex)
					{
						const int maxRuntimeIndex = renderLineMaxRuntimeIndexBefore(
						    std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(renderIndex),
						    nextRenderableIndex);
						if (maxRuntimeIndex < 0)
							continue;
						dropRenderIndex   = renderIndex + 1;
						rebuildStartIndex = maxRuntimeIndex + 1;
						break;
					}
					if (dropRenderIndex < 0)
					{
						recordNativeRestitchFailureDiagnostic(
						    NativeRestitchFailureDiagnosticKind::RangeDropMiss, restitchStartIndex);
						return false;
					}
				}
				else
				{
					dropRenderIndex   = 0;
					rebuildStartIndex = nextRenderableIndex;
				}
			}
		}

		auto runtimeLogicalSourceLinesFrom = [this, &runtimeLines](const int startIndex, int &endExclusive)
		{
			QVector<qint64> sourceLines;
			endExclusive = startIndex;
			for (int index = startIndex; index < runtimeLines.size(); ++index)
			{
				const WorldRuntime::LineEntry &entry = runtimeLines.at(index);
				endExclusive                         = index + 1;
				if (!nativeOutputEntryVisible(entry, index))
					continue;
				sourceLines.push_back(entry.lineNumber);
				if (entry.hardReturn)
					break;
			}
			return sourceLines;
		};

		auto renderLineHasSourceLines =
		    [](const NativeOutputRenderLine &line, const QVector<qint64> &sourceLines)
		{ return nativeRuntimeLineNumbers(line) == sourceLines; };

		int  suffixRenderIndex  = -1;
		int  rebuildEndIndex    = -1;
		auto findReusableSuffix = [&]() -> bool
		{
			if (requestedEndIndexExclusive < 0)
				return false;
			const int firstUnchangedStart = nextRenderableRuntimeIndex(
			    qBound(rebuildStartIndex, requestedEndIndexExclusive, sizeToInt(runtimeLines.size())));
			if (firstUnchangedStart < 0)
				return false;
			int firstUnchangedEnd = firstUnchangedStart + 1;
			if (runtimeLogicalSourceLinesFrom(firstUnchangedStart, firstUnchangedEnd).isEmpty())
				return false;
			const int candidateStartIndex = nextRenderableRuntimeIndex(firstUnchangedEnd);
			if (candidateStartIndex < 0)
				return false;
			int                   candidateEndIndex = candidateStartIndex + 1;
			const QVector<qint64> candidateSourceLines =
			    runtimeLogicalSourceLinesFrom(candidateStartIndex, candidateEndIndex);
			if (candidateSourceLines.isEmpty())
				return false;
			for (int renderIndex = dropRenderIndex;
			     renderIndex < m_nativeRenderModel->m_nativeRenderLineCache.size(); ++renderIndex)
			{
				if (!renderLineHasSourceLines(
				        std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(renderIndex),
				        candidateSourceLines))
					continue;
				suffixRenderIndex = renderIndex;
				rebuildEndIndex   = candidateStartIndex;
				return true;
			}
			return false;
		};
		bool preserveSuffix         = findReusableSuffix();
		int  appendedTailStartIndex = -1;
		if (preserveSuffix && m_nativeRenderModel->m_nativeRuntimeAppendPending)
		{
			const bool exactAppendRange = m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex >= 0 &&
			                              m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive >=
			                                  m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex;
			if (!exactAppendRange ||
			    (m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex < rebuildEndIndex &&
			     m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive > rebuildEndIndex))
			{
				preserveSuffix = false;
			}
			else if (m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex >= rebuildEndIndex &&
			         m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex < runtimeLines.size())
			{
				appendedTailStartIndex = m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex;
			}
		}

#ifndef NDEBUG
		const int droppedNativeCount =
		    (preserveSuffix ? suffixRenderIndex
			                : sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size())) -
		    dropRenderIndex;
		const int rebuiltRuntimeCount =
		    (preserveSuffix ? rebuildEndIndex : sizeToInt(runtimeLines.size())) - rebuildStartIndex;
		++m_nativeRangeRestitchDiagCount;
		m_nativeRangeRestitchDiagMinStart = m_nativeRangeRestitchDiagMinStart < 0
		                                        ? rebuildStartIndex
		                                        : qMin(m_nativeRangeRestitchDiagMinStart, rebuildStartIndex);
		m_nativeRangeRestitchDiagRebuiltTotal += rebuiltRuntimeCount;
		m_nativeRangeRestitchDiagRebuiltMax = qMax(m_nativeRangeRestitchDiagRebuiltMax, rebuiltRuntimeCount);
		m_nativeRangeRestitchDiagDroppedTotal += droppedNativeCount;
		m_nativeRangeRestitchDiagDroppedMax = qMax(m_nativeRangeRestitchDiagDroppedMax, droppedNativeCount);
#endif

		NativeOutputRenderLines preservedSuffix;
		const int removeEndIndex = preserveSuffix
		                               ? suffixRenderIndex
		                               : sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		const QVector<QString> removedText =
		    nativeRenderTextRange(dropRenderIndex, qMax(0, removeEndIndex - dropRenderIndex));
		qint64 preservedRuntimeIndexAdjustment = 0;
		if (preserveSuffix && suffixRenderIndex < m_nativeRenderModel->m_nativeRenderLineCache.size())
		{
			preservedRuntimeIndexAdjustment =
			    m_nativeRenderModel->m_nativeRenderRuntimeIndexBase + rebuildEndIndex -
			    m_nativeRenderModel->m_nativeRenderLineCache.effectiveIndex(suffixRenderIndex);
			preservedSuffix = m_nativeRenderModel->m_nativeRenderLineCache.takeSuffix(suffixRenderIndex);
		}
		if (dropRenderIndex < m_nativeRenderModel->m_nativeRenderLineCache.size())
			m_nativeRenderModel->m_nativeRenderLineCache.remove(
			    dropRenderIndex, m_nativeRenderModel->m_nativeRenderLineCache.size() - dropRenderIndex);
		recordNativeRenderTextEdit(dropRenderIndex, removedText, {});
		if (const int cachePreviousRuntimeIndex = previousRenderableRuntimeIndex(rebuildStartIndex);
		    cachePreviousRuntimeIndex >= 0)
		{
			const WorldRuntime::LineEntry &previousEntry = runtimeLines.at(cachePreviousRuntimeIndex);
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = previousEntry.hardReturn;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = previousEntry;
		}
		else
		{
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = true;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = {};
		}

		bool appendChanged = false;
		appendRuntimeRange(rebuildStartIndex, true, &appendChanged, nullptr, nullptr,
		                   preserveSuffix ? rebuildEndIndex : -1, NativeAppendDiagnosticKind::RangeRestitch);
		const int preservedSuffixCount = sizeToInt(preservedSuffix.size());
		if (!preservedSuffix.isEmpty())
		{
			m_nativeRenderModel->m_nativeRenderLineCache.reserve(
			    m_nativeRenderModel->m_nativeRenderLineCache.size() + preservedSuffix.size());
			m_nativeRenderModel->m_nativeRenderLineCache.appendSuffix(std::move(preservedSuffix),
			                                                          preservedRuntimeIndexAdjustment);
		}
		const int newLineCount         = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		const int postTrimOldLineCount = qMax(0, oldLineCount - trimmedHeadCount);
		const int replaceFirstLine     = qBound(0, dropRenderIndex, postTrimOldLineCount);
		const int removedLastLine      = qBound(replaceFirstLine, removeEndIndex, postTrimOldLineCount);
		const int removedLineCount     = removedLastLine - replaceFirstLine;
		const int dirtyFirstLine       = qBound(0, dropRenderIndex, newLineCount);
		const int insertedLineCount =
		    qBound(0, newLineCount - preservedSuffixCount - dirtyFirstLine, newLineCount - dirtyFirstLine);
		const bool rangeCacheChanged = appendChanged || removedLineCount > 0 || insertedLineCount > 0 ||
		                               headLineRestitched || trimmedHeadCount > 0;
		if (rangeCacheChanged)
		{
			bumpNativeRuntimeRangeRestitchRenderLineCacheRevision(
			    oldLineCount, true, trimmedHeadCount, headLineRestitched ? 0 : dropRenderIndex,
			    headLineRestitched, replaceFirstLine, removedLineCount, insertedLineCount);
		}

		if (appendedTailStartIndex >= 0)
		{
			const WorldRuntime::LineEntry &previousEntry = runtimeLines.at(appendedTailStartIndex - 1);
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = previousEntry.hardReturn;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = previousEntry;
			appendRuntimeRange(appendedTailStartIndex, false, nullptr, nullptr, nullptr, -1,
			                   NativeAppendDiagnosticKind::TailAppend);
		}
		clearPendingNativeRuntimeStructuralEdits();
		runtimeRangeRestitchApplied = true;
		return true;
	};

	auto restitchPendingRuntimeLine = [&]() -> bool
	{
		const int requestedIndex = m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex;
		if (requestedIndex < 0)
			return true;
		m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex = -1;

		if (!m_nativeRenderModel->m_nativeRenderLineCacheValid ||
		    m_nativeRenderModel->m_nativeRenderLineCacheSource != NativeRenderCacheSource::RuntimeLive)
			return true;
		if (m_nativeRenderModel->m_nativeRenderLineCache.isEmpty())
		{
			promoteRuntimeLineRestitchToRange(requestedIndex);
			return false;
		}

		const int runtimeIndex = qBound(0, requestedIndex, sizeToInt(runtimeLines.size()) - 1);
		if (runtimeIndex < 0 || runtimeIndex >= runtimeLines.size())
			return true;

		const WorldRuntime::LineEntry &entry = runtimeLines.at(runtimeIndex);
		if (!nativeOutputEntryVisible(entry, runtimeIndex) || !entry.hardReturn)
		{
			recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::LineHiddenOrOpen,
			                                      runtimeIndex);
			promoteRuntimeLineRestitchToRange(runtimeIndex);
			return false;
		}

		const qint64 runtimeLineNumber = entry.lineNumber;
		const int    renderIndex       = nativeRenderIndexForRuntimeLineNumber(runtimeLineNumber, false);
		if (renderIndex < 0)
		{
			recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::LineRenderMiss,
			                                      runtimeIndex);
			promoteRuntimeLineRestitchToRange(runtimeIndex);
			return false;
		}

		const QVector<qint64> sourceRuntimeLines = nativeRuntimeLineNumbers(
		    std::as_const(m_nativeRenderModel->m_nativeRenderLineCache).at(renderIndex));
		if (sourceRuntimeLines.size() != 1 || sourceRuntimeLines.constFirst() != runtimeLineNumber)
		{
			recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::LineComposite,
			                                      runtimeIndex);
			promoteRuntimeLineRestitchToRange(runtimeIndex);
			return false;
		}

		QDateTime previousLineTime;
		if (runtimeIndex > 0)
			previousLineTime = runtimeLines.at(runtimeIndex - 1).time;

		QString                          displayText(entry.text);
		QVector<WorldRuntime::StyleSpan> displaySpans(entry.spans);
		buildDisplayLine(entry, previousLineTime, displayText, displaySpans);
		const int prefixLength = qMax(0, sizeToInt(displayText.size()) - sizeToInt(entry.text.size()));
		const int textLength   = sizeToInt(displayText.size()) - prefixLength;

		removeNonPositiveStyleSpans(displaySpans);

		NativeOutputRenderLine renderLine;
		renderLine.text                      = std::move(displayText);
		renderLine.spans                     = std::move(displaySpans);
		renderLine.fadeTimestamp             = entry.time;
		renderLine.firstRuntimeLineNumber    = runtimeLineNumber;
		renderLine.lastRuntimeLineNumber     = runtimeLineNumber;
		renderLine.flags                     = entry.flags;
		renderLine.simpleRuntimePrefixLength = prefixLength;
		renderLine.simpleRuntimeTextLength   = textLength;
		renderLine.visualHash                = nativeLineContentHash(renderLine);
		renderLine.sourceRuntimeLineKey      = nativeRuntimeLineKey(renderLine);
		renderLine.firstRuntimeLineIndex = m_nativeRenderModel->m_nativeRenderRuntimeIndexBase + runtimeIndex;

		const int              oldLineCount = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
		const QVector<QString> removedText  = nativeRenderTextRange(renderIndex, 1);
		m_nativeRenderModel->m_nativeRenderLineCache[renderIndex] = std::move(renderLine);
		recordNativeRenderTextEdit(renderIndex, removedText, nativeRenderTextRange(renderIndex, 1));
		if (const WorldView *const reviewOwner = outputKeyboardReviewOwnerForRenderUpdate();
		    reviewOwner && reviewOwner->m_outputKeyboardReview->source.lineNumber == runtimeLineNumber)
		{
			reviewOwner->m_outputKeyboardReview->rebuiltSource =
			    reviewOwner->outputKeyboardReviewSourceLocation(
			        renderIndex, {runtimeLineNumber, 0, prefixLength, prefixLength, textLength});
		}
		if (runtimeIndex == 0)
			m_nativeRenderModel->m_nativeCachedRuntimeFirstEntry = entry;
		if (runtimeIndex == runtimeLines.size() - 1)
		{
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = entry.hardReturn;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = entry;
		}
		++m_nativeRenderCacheIncrementalUpdates;
		bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::RuntimeLineRestitch, oldLineCount,
		                                  renderIndex == oldLineCount - 1, 0, renderIndex);
		return true;
	};

	if (!restitchPendingRuntimeRange())
	{
		incrementRebuildReason(RuntimeRebuildReason::RestitchFailure);
		softRebuildFromRuntime(runtimeNowContiguous, finalizeRuntimeCacheMetadata,
		                       NativeAppendDiagnosticKind::SoftRestitchFailure);
		return finalizeNativeOutputRenderLines();
	}
	if (runtimeRangeRestitchApplied)
	{
		finalizeRuntimeCacheMetadata(runtimeNowContiguous);
		return finalizeNativeOutputRenderLines();
	}

	if (!restitchPendingRuntimeLine())
	{
		if (!restitchPendingRuntimeRange())
		{
			incrementRebuildReason(RuntimeRebuildReason::RestitchFailure);
			softRebuildFromRuntime(runtimeNowContiguous, finalizeRuntimeCacheMetadata,
			                       NativeAppendDiagnosticKind::SoftRestitchFailure);
			return finalizeNativeOutputRenderLines();
		}
		if (runtimeRangeRestitchApplied)
		{
			finalizeRuntimeCacheMetadata(runtimeNowContiguous);
			return finalizeNativeOutputRenderLines();
		}
	}

	if (!restitchPendingRuntimeTail())
	{
		if (!restitchPendingRuntimeRange())
		{
			incrementRebuildReason(RuntimeRebuildReason::RestitchFailure);
			softRebuildFromRuntime(runtimeNowContiguous, finalizeRuntimeCacheMetadata,
			                       NativeAppendDiagnosticKind::SoftRestitchFailure);
			return finalizeNativeOutputRenderLines();
		}
		if (runtimeRangeRestitchApplied)
		{
			finalizeRuntimeCacheMetadata(runtimeNowContiguous);
			return finalizeNativeOutputRenderLines();
		}
	}

	auto processNonContiguousCache = [&]()
	{
		const bool sameCount = runtimeLines.size() == m_nativeRenderModel->m_nativeCachedRuntimeCount;
		if (sameCount &&
		    lineEntriesEquivalentForCache(runtimeLines.first(),
		                                  m_nativeRenderModel->m_nativeCachedRuntimeFirstEntry) &&
		    lineEntriesEquivalentForCache(runtimeLines.last(),
		                                  m_nativeRenderModel->m_nativeCachedRuntimeLastEntry))
		{
			finalizeRuntimeCacheMetadata(runtimeNowContiguous);
			return;
		}

		const bool structuralChange = newFirstLineNumber != oldFirstLineNumber ||
		                              newLastLineNumber != oldLastLineNumber ||
		                              runtimeLines.size() != m_nativeRenderModel->m_nativeCachedRuntimeCount;
		if (m_nativeRenderModel->m_nativeCachedRuntimeCount > 0 && structuralChange)
		{
			int overlapLastIndex = -1;
			for (qsizetype i = runtimeLines.size(); i > 0; --i)
			{
				const qsizetype                index       = i - 1;
				const WorldRuntime::LineEntry &runtimeLine = runtimeLines.at(index);
				if (runtimeLine.lineNumber !=
				        m_nativeRenderModel->m_nativeCachedRuntimeLastEntry.lineNumber ||
				    !lineEntriesEquivalentForCache(runtimeLine,
				                                   m_nativeRenderModel->m_nativeCachedRuntimeLastEntry))
				{
					continue;
				}
				overlapLastIndex = sizeToInt(index);
				break;
			}

			if (overlapLastIndex >= 0)
			{
				const int oldLineCountBeforeHeadTrim =
				    sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
				bool      cacheTrimmed       = false;
				bool      headLineRestitched = false;
				int       trimmedHeadCount   = 0;
				const int appendStartIndex   = overlapLastIndex + 1;
				if (!reconcileRemovedRuntimeHead(m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending,
				                                 cacheTrimmed, headLineRestitched, trimmedHeadCount))
				{
					recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::HeadTrim,
					                                      qMax(0, overlapLastIndex));
					incrementRebuildReason(RuntimeRebuildReason::RestitchFailure);
					softRebuildFromRuntime(runtimeNowContiguous, finalizeRuntimeCacheMetadata,
					                       NativeAppendDiagnosticKind::SoftRestitchFailure);
					return;
				}

				if (appendStartIndex < runtimeLines.size())
				{
					if (cacheTrimmed || headLineRestitched)
					{
						bool                             appendChanged     = false;
						bool                             appendTailMutated = false;
						const NativeAppendDiagnosticKind diagnosticKind =
						    cacheTrimmed ? NativeAppendDiagnosticKind::HeadTrimTailAppend
							             : NativeAppendDiagnosticKind::NonContiguousTailAppend;
						appendRuntimeRange(appendStartIndex, true, &appendChanged, &appendTailMutated,
						                   nullptr, -1, diagnosticKind);
						if (appendChanged)
						{
							const NativeRenderCacheDeltaKind deltaKind =
							    cacheTrimmed ? NativeRenderCacheDeltaKind::HeadTrimTailAppend
								             : NativeRenderCacheDeltaKind::TailAppend;
							bumpNativeRenderLineCacheRevision(deltaKind, oldLineCountBeforeHeadTrim,
							                                  appendTailMutated, trimmedHeadCount, 0,
							                                  headLineRestitched, true);
						}
						else
						{
							bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::HeadMutation,
							                                  oldLineCountBeforeHeadTrim, false,
							                                  trimmedHeadCount, 0, headLineRestitched);
						}
					}
					else
					{
						appendRuntimeRange(appendStartIndex, false, nullptr, nullptr, nullptr, -1,
						                   NativeAppendDiagnosticKind::NonContiguousTailAppend);
					}
				}
				else if (cacheTrimmed)
				{
					bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::HeadMutation,
					                                  oldLineCountBeforeHeadTrim, false, trimmedHeadCount, 0,
					                                  headLineRestitched);
				}

				finalizeRuntimeCacheMetadata(runtimeNowContiguous);
				return;
			}

			incrementRebuildReason(RuntimeRebuildReason::NonContiguousNoOverlap);
			softRebuildFromRuntime(runtimeNowContiguous, finalizeRuntimeCacheMetadata,
			                       NativeAppendDiagnosticKind::SoftNonContiguousNoOverlap);
			return;
		}

		incrementRebuildReason(RuntimeRebuildReason::RuntimeDisjoint);
		softRebuildFromRuntime(runtimeNowContiguous, finalizeRuntimeCacheMetadata,
		                       NativeAppendDiagnosticKind::SoftRuntimeDisjoint);
	};

	if (!m_nativeRenderModel->m_nativeCachedRuntimeLineNumbersContiguous)
	{
		processNonContiguousCache();
		return finalizeNativeOutputRenderLines();
	}

	if (newFirstLineNumber == oldFirstLineNumber && newLastLineNumber == oldLastLineNumber &&
	    runtimeLines.size() == m_nativeRenderModel->m_nativeCachedRuntimeCount)
	{
		if (runtimeLines.last().hardReturn != m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn)
		{
			// Last-line hard-return flips do not change rendered text; keep the cache
			// and only refresh tail metadata used by partial overlay stitching.
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = runtimeLines.last().hardReturn;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = runtimeLines.last();
		}
		return finalizeNativeOutputRenderLines();
	}

	if (newFirstLineNumber < oldFirstLineNumber || newFirstLineNumber > oldLastLineNumber + 1 ||
	    newLastLineNumber < newFirstLineNumber)
	{
		incrementRebuildReason(RuntimeRebuildReason::RuntimeDisjoint);
		softRebuildFromRuntime(runtimeNowContiguous, finalizeRuntimeCacheMetadata,
		                       NativeAppendDiagnosticKind::SoftRuntimeDisjoint);
		return finalizeNativeOutputRenderLines();
	}

	if (!runtimeNowContiguous)
	{
		processNonContiguousCache();
		return finalizeNativeOutputRenderLines();
	}

	const int oldLineCountBeforeHeadTrim = sizeToInt(m_nativeRenderModel->m_nativeRenderLineCache.size());
	bool      cacheTrimmed               = false;
	bool      headLineRestitched         = false;
	int       trimmedHeadCount           = 0;
	if (!reconcileRemovedRuntimeHead(m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending,
	                                 cacheTrimmed, headLineRestitched, trimmedHeadCount))
	{
		recordNativeRestitchFailureDiagnostic(NativeRestitchFailureDiagnosticKind::HeadTrim,
		                                      qMax(0, trimmedHeadCount));
		incrementRebuildReason(RuntimeRebuildReason::RestitchFailure);
		softRebuildFromRuntime(true, finalizeRuntimeCacheMetadata,
		                       NativeAppendDiagnosticKind::SoftRestitchFailure);
		return finalizeNativeOutputRenderLines();
	}

	if (newLastLineNumber > oldLastLineNumber)
	{
		const qint64 appendStartLineNumber = oldLastLineNumber + 1;
		int          appendStartIndex      = static_cast<int>(appendStartLineNumber - newFirstLineNumber);
		if (appendStartIndex < 0 || appendStartIndex >= runtimeLines.size())
		{
			appendStartIndex = findRuntimeLineIndexByNumberNear(runtimeLines, appendStartLineNumber,
			                                                    sizeToInt(runtimeLines.size()) - 1, true);
			if (appendStartIndex < 0 || appendStartIndex >= runtimeLines.size())
			{
				incrementRebuildReason(RuntimeRebuildReason::AppendStartOutOfRange);
				softRebuildFromRuntime(true, finalizeRuntimeCacheMetadata,
				                       NativeAppendDiagnosticKind::SoftAppendStartOutOfRange);
				return finalizeNativeOutputRenderLines();
			}
		}
		if (appendStartIndex > 0 && appendStartIndex - 1 < runtimeLines.size())
		{
			const WorldRuntime::LineEntry &runtimePreviousEntry      = runtimeLines.at(appendStartIndex - 1);
			m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = runtimePreviousEntry.hardReturn;
			m_nativeRenderModel->m_nativeCachedRuntimeLastEntry      = runtimePreviousEntry;
		}
		if (cacheTrimmed || headLineRestitched)
		{
			bool                             appendChanged     = false;
			bool                             appendTailMutated = false;
			const NativeAppendDiagnosticKind diagnosticKind =
			    cacheTrimmed ? NativeAppendDiagnosticKind::HeadTrimTailAppend
				             : NativeAppendDiagnosticKind::TailAppend;
			appendRuntimeRange(appendStartIndex, true, &appendChanged, &appendTailMutated, nullptr, -1,
			                   diagnosticKind);
			if (appendChanged)
			{
				const NativeRenderCacheDeltaKind deltaKind =
				    cacheTrimmed ? NativeRenderCacheDeltaKind::HeadTrimTailAppend
					             : NativeRenderCacheDeltaKind::TailAppend;
				bumpNativeRenderLineCacheRevision(deltaKind, oldLineCountBeforeHeadTrim, appendTailMutated,
				                                  trimmedHeadCount, 0, headLineRestitched, true);
			}
			else
			{
				bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::HeadMutation,
				                                  oldLineCountBeforeHeadTrim, false, trimmedHeadCount, 0,
				                                  headLineRestitched);
			}
		}
		else
		{
			appendRuntimeRange(appendStartIndex, false, nullptr, nullptr, nullptr, -1,
			                   NativeAppendDiagnosticKind::TailAppend);
		}
	}
	else if (cacheTrimmed)
	{
		bumpNativeRenderLineCacheRevision(NativeRenderCacheDeltaKind::HeadMutation,
		                                  oldLineCountBeforeHeadTrim, false, trimmedHeadCount, 0,
		                                  headLineRestitched);
	}

	finalizeRuntimeCacheMetadata(true);
	return finalizeNativeOutputRenderLines();
}

bool WorldView::nativeOutputInteractionActive() const
{
	if (m_destroying)
		return false;
	if (!m_nativeOutputCanvas || !m_nativeOutputCanvas->isVisible() || !isVisible())
		return false;
	const bool outputVisible = m_output && m_output->viewport() && m_output->viewport()->isVisible();
	const bool liveVisible =
	    m_liveOutput && m_liveOutput->viewport() && m_liveOutput->viewport()->isVisible();
	return outputVisible || liveVisible;
}

bool WorldView::nativeOutputHitTest(const WrapTextBrowser *view, const QPoint &viewPos,
                                    NativeOutputPosition &position, QString *href, QString *hint,
                                    const bool allowCacheBuild, const bool requireTextHit,
                                    bool *const textHit) const
{
	position = {};
	if (href)
		href->clear();
	if (hint)
		hint->clear();
	if (textHit)
		*textHit = false;
	if (!nativeOutputInteractionActive() || !view || !view->viewport())
		return false;

	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return false;

	const QRect viewportRect = view->viewport()->rect();
	if (viewportRect.width() <= 0 || viewportRect.height() <= 0)
		return false;

	const int    x = qBound(0, viewPos.x(), viewportRect.width() - 1);
	const int    y = qBound(0, viewPos.y(), viewportRect.height() - 1);

	const bool   wrapEnabled          = view->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int    wrapWidthPixels      = nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int    localWrapWidthPixels = nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int    lineSpacing          = qMax(0, m_lineSpacing);
	const QFont &layoutFont           = view->font();
	const bool   cacheReadyForHitTest =
	    nativeLayoutRangeStateReadyFor(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacing, layoutFont);
	if (!allowCacheBuild && !cacheReadyForHitTest)
		return false;
	if (!cacheReadyForHitTest)
	{
		if (!prepareNativeLayoutRangeState(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacing,
		                                   layoutFont))
			return false;
	}
	qreal docY =
	    m_nativeLayoutHeightIndex.size() == lines.size() ? m_nativeLayoutHeightIndex.totalHeight() : 0.0;

	const int nativeMaxScroll = qMax(0, static_cast<int>(std::ceil(docY)) - viewportRect.height());
	const NativeOutputScrollState scrollState      = nativeOutputScrollState(view);
	const int                     scrollY          = scrollState.valid ? qMax(0, scrollState.value) : 0;
	const int                     scrollMax        = scrollState.valid ? qMax(0, scrollState.maximum) : 0;
	int                           effectiveScrollY = 0;
	if (nativeMaxScroll > 0)
	{
		if (scrollMax > 0)
		{
			const double ratio = static_cast<double>(scrollY) / static_cast<double>(scrollMax);
			effectiveScrollY =
			    qBound(0, static_cast<int>(std::round(ratio * nativeMaxScroll)), nativeMaxScroll);
		}
		else
			effectiveScrollY = qBound(0, scrollY, nativeMaxScroll);
	}

	qreal yDoc      = static_cast<qreal>(effectiveScrollY) + static_cast<qreal>(y);
	int   lineIndex = qBound(0, nativeLayoutLineAtY(yDoc), sizeToInt(lines.size()) - 1);
	if (allowCacheBuild &&
	    ensureNativeLayoutRange(lines, qMax(0, lineIndex - 2),
	                            qMin(sizeToInt(lines.size()) - 1, lineIndex + 2), wrapWidthPixels,
	                            localWrapWidthPixels, lineSpacing, layoutFont))
	{
		docY =
		    m_nativeLayoutHeightIndex.size() == lines.size() ? m_nativeLayoutHeightIndex.totalHeight() : 0.0;
		const int updatedNativeMaxScroll = qMax(0, static_cast<int>(std::ceil(docY)) - viewportRect.height());
		if (updatedNativeMaxScroll > 0)
		{
			if (scrollMax > 0)
			{
				const double ratio = static_cast<double>(scrollY) / static_cast<double>(scrollMax);
				effectiveScrollY   = qBound(0, static_cast<int>(std::round(ratio * updatedNativeMaxScroll)),
				                            updatedNativeMaxScroll);
			}
			else
				effectiveScrollY = qBound(0, scrollY, updatedNativeMaxScroll);
		}
		else
		{
			effectiveScrollY = 0;
		}
		yDoc      = static_cast<qreal>(effectiveScrollY) + static_cast<qreal>(y);
		lineIndex = qBound(0, nativeLayoutLineAtY(yDoc), sizeToInt(lines.size()) - 1);
	}

	const NativeOutputRenderLine &line = lines.at(lineIndex);
	if (line.text.isEmpty())
	{
		if (requireTextHit)
			return false;
		position = {lineIndex, 0};
		return true;
	}

	const QTextLayout *layout = nativeLayoutForLine(lineIndex);
	if (!layout || layout->lineCount() <= 0)
	{
		if (requireTextHit)
			return false;
		position = {lineIndex, 0};
		return true;
	}

	const int    rowCount    = qMax(1, layout->lineCount());
	const qint64 documentRow = m_nativeLayoutHeightIndex.rowAtY(yDoc);
	const qint64 firstRow    = m_nativeLayoutHeightIndex.rowPrefixAt(lineIndex);
	const int    row         = static_cast<int>(
	    qBound<qint64>(qint64{0}, documentRow - firstRow, static_cast<qint64>(rowCount - 1)));
	const QTextLine targetRow = layout->lineAt(row);
	if (!targetRow.isValid())
	{
		if (requireTextHit)
			return false;
		position = {lineIndex, 0};
		return true;
	}

	const int   rowStartColumn  = targetRow.textStart();
	const int   rowEndColumn    = rowStartColumn + targetRow.textLength();
	const qreal rowLeft         = targetRow.cursorToX(rowStartColumn);
	const qreal rowRight        = targetRow.cursorToX(rowEndColumn);
	const qreal minX            = qMin(rowLeft, rowRight);
	const qreal maxX            = qMax(rowLeft, rowRight);
	const bool  insideTextRow   = static_cast<qreal>(x) >= minX && static_cast<qreal>(x) < maxX;
	const bool  resolvedTextHit = insideTextRow && rowEndColumn > rowStartColumn;
	if (textHit)
		*textHit = resolvedTextHit;
	if (requireTextHit && !resolvedTextHit)
		return false;

	int column = targetRow.xToCursor(static_cast<qreal>(x), QTextLine::CursorBetweenCharacters);
	column     = qBound(rowStartColumn, column, rowEndColumn);
	position   = {lineIndex, column};

	if (href || hint)
	{
		if (!resolvedTextHit)
			return true;

		const int textSize = sizeToInt(line.text.size());
		int       probe    = column;
		if (probe >= rowEndColumn)
			probe = rowEndColumn - 1;
		if (textSize > 0 && probe >= textSize)
			probe = textSize - 1;

		int offset = 0;
		for (const WorldRuntime::StyleSpan &span : line.spans)
		{
			const int spanLength = qMax(0, span.length);
			if (spanLength <= 0)
				continue;
			const int spanStart = offset;
			const int spanEnd   = offset + spanLength;
			offset              = spanEnd;
			if (probe < spanStart || probe >= spanEnd)
				continue;
			if (!isActionLinkType(span.actionType) || span.action.isEmpty() ||
			    hasUnresolvedMxpTextEntityReference(span.action))
				break;
			if (href)
				*href = span.action.trimmed();
			if (hint)
				*hint = span.hint.trimmed();
			break;
		}
	}

	return true;
}

bool WorldView::nativeOutputCharacterRect(const WrapTextBrowser *view, const NativeOutputPosition &position,
                                          QRect &globalRect) const
{
	globalRect = {};
	if (!nativeOutputInteractionActive() || !view || !view->viewport())
		return false;

	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return false;

	const QRect viewportRect = view->viewport()->rect();
	if (viewportRect.width() <= 0 || viewportRect.height() <= 0)
		return false;

	const int    lineCount = sizeToInt(lines.size());
	const int    lineIndex = qBound(0, position.line, lineCount - 1);

	const bool   wrapEnabled          = view->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int    wrapWidthPixels      = nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int    localWrapWidthPixels = nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int    lineSpacing          = qMax(0, m_lineSpacing);
	const QFont &layoutFont           = view->font();

	static_cast<void>(ensureNativeLayoutRange(
	    lines, qMax(0, lineIndex - 2), qMin(sizeToInt(lines.size()) - 1, lineIndex + 2), wrapWidthPixels,
	    localWrapWidthPixels, lineSpacing, layoutFont));

	if (m_nativeLayoutHeightIndex.size() != lines.size())
		return false;

	const qreal docY =
	    m_nativeLayoutHeightIndex.size() == lines.size() ? m_nativeLayoutHeightIndex.totalHeight() : 0.0;
	const int nativeMaxScroll = qMax(0, static_cast<int>(std::ceil(docY)) - viewportRect.height());
	const NativeOutputScrollState scrollState = nativeOutputScrollState(view);
	const int                     scrollY     = scrollState.valid ? qMax(0, scrollState.value) : 0;
	const int                     scrollMax   = scrollState.valid ? qMax(0, scrollState.maximum) : 0;

	int                           effectiveScrollY = 0;
	if (nativeMaxScroll > 0)
	{
		if (scrollMax > 0)
		{
			const double ratio = static_cast<double>(scrollY) / static_cast<double>(scrollMax);
			effectiveScrollY =
			    qBound(0, static_cast<int>(std::round(ratio * nativeMaxScroll)), nativeMaxScroll);
		}
		else
			effectiveScrollY = qBound(0, scrollY, nativeMaxScroll);
	}

	const qreal                   lineTop    = nativeLayoutCumulativeHeightAt(lineIndex);
	const qreal                   lineBottom = nativeLayoutCumulativeHeightAt(lineIndex + 1);
	const qreal                   lineHeight = qMax<qreal>(1.0, lineBottom - lineTop);
	const NativeOutputRenderLine &line       = lines.at(lineIndex);

	const QTextLayout            *layout = nativeLayoutForLine(lineIndex);
	if (line.text.isEmpty() || !layout || layout->lineCount() <= 0)
	{
		const QRect localRect(0, static_cast<int>(std::floor(lineTop - effectiveScrollY)), 1,
		                      qMax(1, static_cast<int>(std::ceil(lineHeight))));
		const QRect visibleRect = localRect.intersected(viewportRect);
		if (visibleRect.isEmpty())
			return false;
		globalRect = QRect(view->viewport()->mapToGlobal(visibleRect.topLeft()), visibleRect.size());
		return true;
	}

	const int textSize = sizeToInt(line.text.size());
	const int column   = qBound(0, position.column, textSize);

	QTextLine targetRow;
	int       targetRowIndex = 0;
	for (int i = 0; i < layout->lineCount(); ++i)
	{
		const QTextLine row      = layout->lineAt(i);
		const int       rowStart = row.textStart();
		const int       rowEnd   = rowStart + row.textLength();
		if (column < rowEnd || i == layout->lineCount() - 1)
		{
			targetRow      = row;
			targetRowIndex = i;
			break;
		}
	}
	if (!targetRow.isValid())
		return false;

	const int   rowStartColumn = targetRow.textStart();
	const int   rowEndColumn   = rowStartColumn + targetRow.textLength();
	const int   leadingColumn  = qBound(rowStartColumn, column, rowEndColumn);
	const int   trailingColumn = qBound(rowStartColumn, leadingColumn + 1, rowEndColumn);
	const qreal leadingX       = targetRow.cursorToX(leadingColumn);
	const qreal trailingX =
	    trailingColumn > leadingColumn ? targetRow.cursorToX(trailingColumn) : leadingX + 1.0;
	const qreal  leftX       = qMin(leadingX, trailingX);
	const qreal  rightX      = qMax(leadingX, trailingX);
	const qint64 documentRow = m_nativeLayoutHeightIndex.rowPrefixAt(lineIndex) + targetRowIndex;
	const qreal  rowTop      = m_nativeLayoutHeightIndex.rowAdvance().yForRows(documentRow);
	const qreal  rowBottom   = m_nativeLayoutHeightIndex.rowAdvance().yForRows(documentRow + 1);
	const QRect  localRect(static_cast<int>(std::floor(leftX)),
	                       static_cast<int>(std::floor(rowTop - effectiveScrollY)),
	                       qMax(1, static_cast<int>(std::ceil(rightX - leftX))),
	                       qMax(1, static_cast<int>(std::ceil(rowBottom - rowTop))));
	const QRect  visibleRect = localRect.intersected(viewportRect);
	if (visibleRect.isEmpty())
		return false;

	globalRect = QRect(view->viewport()->mapToGlobal(visibleRect.topLeft()), visibleRect.size());
	return true;
}

void WorldView::scrollNativeOutputRangeIntoView(const WrapTextBrowser *view, int firstLine, int lastLine,
                                                const bool notifyReviewTarget) const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty() || !view || !view->viewport())
		return;

	QScrollBar *const bar = view->verticalScrollBar();
	if (!bar)
		return;

	const QRect viewportRect = view->viewport()->rect();
	if (viewportRect.isEmpty())
		return;

	firstLine = qBound(0, firstLine, sizeToInt(lines.size()) - 1);
	lastLine  = qBound(0, lastLine, sizeToInt(lines.size()) - 1);
	if (firstLine > lastLine)
		std::swap(firstLine, lastLine);

	const bool   wrapEnabled          = view->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int    wrapWidthPixels      = nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int    localWrapWidthPixels = nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int    lineSpacingSetting   = qMax(0, m_lineSpacing);
	const QFont &layoutFont           = view->font();
	ensureNativeLayoutCaches(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting, layoutFont);
	const bool layoutHeightChanged = ensureNativeLayoutRange(
	    lines, firstLine, lastLine, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting, layoutFont);
	if (layoutHeightChanged)
		syncNativeOutputScrollBarsFromLayout(lines, false);

	if (m_nativeLayoutHeightIndex.size() != lines.size())
		return;

	const int rangeTop = qMax(0, static_cast<int>(std::floor(nativeLayoutCumulativeHeightAt(firstLine))));
	const int rangeBottom =
	    qMax(rangeTop + 1, static_cast<int>(std::ceil(nativeLayoutCumulativeHeightAt(lastLine + 1))));

	const NativeOutputScrollState scrollState = nativeOutputScrollState(view);
	if (!scrollState.valid)
		return;
	const int currentTop    = scrollState.value;
	const int pageStep      = qMax(1, scrollState.pageStep);
	const int currentBottom = currentTop + pageStep;
	int       target        = currentTop;
	if (rangeTop < currentTop)
		target = rangeTop;
	else if (rangeBottom > currentBottom)
		target = rangeBottom - pageStep;

	target                   = qBound(scrollState.minimum, target, scrollState.maximum);
	const bool primaryOutput = view == m_output;
	if (target == scrollState.value)
	{
		if (primaryOutput)
			const_cast<WorldView *>(this)->syncOutputScrollbackReviewState(notifyReviewTarget);
		return;
	}
	const_cast<WorldView *>(this)->setSemanticOutputScrollPosition(bar, target);
	if (primaryOutput)
		const_cast<WorldView *>(this)->syncOutputScrollbackReviewState(notifyReviewTarget);
}

bool WorldView::nativeOutputHitTestGlobal(const QPoint &globalPos, WrapTextBrowser *&view,
                                          NativeOutputPosition &position, QString *href, QString *hint,
                                          const bool allowCacheBuild, const bool requireTextHit,
                                          bool *const textHit) const
{
	view     = nullptr;
	position = {};
	if (textHit)
		*textHit = false;
	if (!nativeOutputInteractionActive())
		return false;

	auto tryView = [this, &globalPos, &view, &position, href, hint, allowCacheBuild, requireTextHit,
	                textHit](WrapTextBrowser *candidate)
	{
		if (!candidate || !candidate->isVisible() || !candidate->viewport())
			return false;
		const QPoint local = candidate->viewport()->mapFromGlobal(globalPos);
		if (!candidate->viewport()->rect().contains(local))
			return false;
		if (!nativeOutputHitTest(candidate, local, position, href, hint, allowCacheBuild, requireTextHit,
		                         textHit))
		{
			return false;
		}
		view = candidate;
		return true;
	};

	if (tryView(m_liveOutput))
		return true;
	return tryView(m_output);
}

bool WorldView::nativeOutputDragHitTestGlobal(const QPoint &globalPos, NativeOutputPosition &position,
                                              QString *href, QString *hint, bool *const textHit) const
{
	position = {};
	if (href)
		href->clear();
	if (hint)
		hint->clear();
	if (textHit)
		*textHit = false;
	const WrapTextBrowser *const source = m_nativeOutputSelection.sourceView;
	if (!nativeOutputInteractionActive() || !source || !source->isVisible() || !source->viewport() ||
	    !source->viewport()->isVisible())
		return false;
	const QRect viewportRect = source->viewport()->rect();
	if (viewportRect.isEmpty())
		return false;
	QPoint local = source->viewport()->mapFromGlobal(globalPos);
	local.setX(qBound(viewportRect.left(), local.x(), viewportRect.right()));
	local.setY(qBound(viewportRect.top(), local.y(), viewportRect.bottom()));
	return nativeOutputHitTest(source, local, position, href, hint, true, false, textHit);
}

bool WorldView::nativeOutputHitTestForMouseEvent(const QWidget *watched, const QMouseEvent *event,
                                                 WrapTextBrowser *&view, QPoint &viewPos,
                                                 NativeOutputPosition &position, QString *href, QString *hint,
                                                 const bool allowCacheBuild, bool *const textHit) const
{
	view     = nullptr;
	viewPos  = {};
	position = {};
	if (href)
		href->clear();
	if (hint)
		hint->clear();
	if (textHit)
		*textHit = false;
	if (!watched || !event || !nativeOutputInteractionActive())
		return false;

	if (watched == m_output || watched == (m_output ? m_output->viewport() : nullptr))
		view = m_output;
	else if (watched == m_liveOutput || watched == (m_liveOutput ? m_liveOutput->viewport() : nullptr))
		view = m_liveOutput;
	if (!view || !view->viewport())
		return false;

	if (watched == view->viewport())
		viewPos = event->position().toPoint();
	else if (watched == view)
		viewPos = view->viewport()->mapFrom(view, event->position().toPoint());
	else
		viewPos = view->viewport()->mapFromGlobal(event->globalPosition().toPoint());

	if (!view->viewport()->rect().contains(viewPos))
		return false;
	return nativeOutputHitTest(view, viewPos, position, href, hint, allowCacheBuild, false, textHit);
}

void WorldView::applyResolvedOutputSelection(const bool hasSelection, const int startLine,
                                             const int startColumn, const int endLine, const int endColumn,
                                             const bool allowClipboardCopy)
{
	const bool selectionSame =
	    (hasSelection == m_hasOutputSelection && startLine == m_lastSelectionStartLine &&
		 startColumn == m_lastSelectionStartColumn && endLine == m_lastSelectionEndLine &&
		 endColumn == m_lastSelectionEndColumn);
	if (selectionSame)
		return;

	m_hasOutputSelection       = hasSelection;
	m_lastSelectionStartLine   = startLine;
	m_lastSelectionStartColumn = startColumn;
	m_lastSelectionEndLine     = endLine;
	m_lastSelectionEndColumn   = endColumn;

	if (allowClipboardCopy && hasSelection && m_runtime)
	{
		const QMap<QString, QString> &attrs   = m_runtime->worldAttributes();
		auto                          enabled = [](const QString &value)
		{
			return value == QStringLiteral("1") ||
			       value.compare(QStringLiteral("y"), Qt::CaseInsensitive) == 0 ||
			       value.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
		};
		if (enabled(attrs.value(QStringLiteral("copy_selection_to_clipboard"))))
		{
			if (enabled(attrs.value(QStringLiteral("auto_copy_to_clipboard_in_html"))))
				copySelectionAsHtml();
			else
				copySelection();
		}
	}

	emit outputSelectionChanged();
	if (m_commandInteractionEnabled && m_runtime)
		m_runtime->notifyOutputSelectionChanged();
}

void WorldView::clearNativeOutputSelection(const bool notify, const bool preserveFindReview)
{
	m_selectionAutoScrollTimer->stop();
	const bool hadNativeSelection = m_nativeOutputSelection.hasSelection;
	const bool hadNativeState = m_nativeOutputSelection.hasSelection || m_nativeOutputSelection.dragging ||
	                            m_nativeOutputSelection.sourceView != nullptr;
	if (!preserveFindReview && hadNativeState && m_outputKeyboardReview &&
	    m_outputKeyboardReview->pendingFind)
		m_outputKeyboardReview.reset();
	const QRect oldPaneRect              = nativeOutputSelectionRepaintRect(m_nativeOutputSelection);
	m_nativeOutputSelection              = {};
	m_nativeOutputWordSelectionCandidate = {};
	m_nativeOutputTripleClickTimer.invalidate();
	m_nativeOutputTripleClickView           = nullptr;
	m_nativeOutputTripleClickGlobalPosition = {};
	m_nativeSelectionPendingHeadTrimLines   = 0;
	if (oldPaneRect.isValid())
		requestNativeOutputRepaint(oldPaneRect);
	if (hadNativeState)
		clearAccessibleOutputSelectionReviewState();
	if (hadNativeSelection)
		notifyAccessibleOutputSelectionCleared();
	if (notify && hadNativeState)
		applyResolvedOutputSelection(false, 0, 0, 0, 0);
}

WorldView::NativeOutputPositionIdentity
WorldView::nativeOutputIdentityForPosition(const NativeOutputRenderLines &lines,
                                           const NativeOutputPosition    &position)
{
	if (position.line < 0 || position.line >= sizeToInt(lines.size()))
		return {};

	const NativeOutputRenderLine &line = lines.at(position.line);
	if (line.firstRuntimeLineNumber <= 0 && line.lastRuntimeLineNumber <= 0)
		return {};
	return {
	    nativeRuntimeLineKey(line),
	    line.firstRuntimeLineNumber,
	    line.lastRuntimeLineNumber,
	};
}

bool WorldView::remapNativeOutputPosition(NativeOutputPosition               &position,
                                          const NativeOutputPositionIdentity &identity,
                                          const NativeOutputRenderLines &lines, const int expectedLineIndex)
{
	if (lines.isEmpty())
		return false;

	auto lineMatchesIdentity = [&lines, &identity](const int lineIndex)
	{
		if (lineIndex < 0 || lineIndex >= sizeToInt(lines.size()))
			return false;
		if (identity.firstRuntimeLineNumber <= 0 && identity.lastRuntimeLineNumber <= 0)
			return false;
		const NativeOutputRenderLine &line = lines.at(lineIndex);
		if (identity.lineKey != 0 && nativeRuntimeLineKey(line) == identity.lineKey)
			return true;
		if (identity.firstRuntimeLineNumber > 0 &&
		    nativeRuntimeLineRangeContains(line, identity.firstRuntimeLineNumber))
		{
			return true;
		}
		return identity.lastRuntimeLineNumber > 0 &&
		       nativeRuntimeLineRangeContains(line, identity.lastRuntimeLineNumber);
	};

	const int maxLine       = sizeToInt(lines.size()) - 1;
	const int expectedIndex = qBound(0, expectedLineIndex, maxLine);
	if (lineMatchesIdentity(expectedIndex))
	{
		position.line   = expectedIndex;
		position.column = qBound(0, position.column, sizeToInt(lines.at(position.line).text.size()));
		return true;
	}
	if (lineMatchesIdentity(position.line))
	{
		position.line   = qBound(0, position.line, maxLine);
		position.column = qBound(0, position.column, sizeToInt(lines.at(position.line).text.size()));
		return true;
	}

	const int searchRadius = qMin(512, maxLine);
	for (int distance = 1; distance <= searchRadius; ++distance)
	{
		const int beforeIndex = expectedIndex - distance;
		if (lineMatchesIdentity(beforeIndex))
		{
			position.line   = beforeIndex;
			position.column = qBound(0, position.column, sizeToInt(lines.at(position.line).text.size()));
			return true;
		}
		const int afterIndex = expectedIndex + distance;
		if (lineMatchesIdentity(afterIndex))
		{
			position.line   = afterIndex;
			position.column = qBound(0, position.column, sizeToInt(lines.at(position.line).text.size()));
			return true;
		}
	}

	const int lineCount = sizeToInt(lines.size());
	for (int lineIndex = 0; lineIndex < lineCount; ++lineIndex)
	{
		if (!lineMatchesIdentity(lineIndex))
			continue;
		position.line   = lineIndex;
		position.column = qBound(0, position.column, sizeToInt(lines.at(position.line).text.size()));
		return true;
	}
	return false;
}

QVector<WorldView::NativeOutputSourceFragment>
WorldView::nativeOutputSourceFragments(const NativeOutputRenderLines &lines, const int lineIndex) const
{
	QVector<NativeOutputSourceFragment> fragments;
	if (lineIndex < 0 || lineIndex >= sizeToInt(lines.size()))
		return fragments;
	const NativeOutputRenderLine &line = lines.at(lineIndex);
	auto appendRuntimeSource = [&fragments](const qint64 lineNumber, const int prefixStart,
	                                        const int prefixLength, const int textStart, const int textLength)
	{
		if (prefixLength > 0)
		{
			fragments.push_back({NativeOutputSourceFragmentKind::RuntimeLinePrefix, lineNumber, 0,
			                     prefixStart, prefixLength});
		}
		fragments.push_back(
		    {NativeOutputSourceFragmentKind::RuntimeLine, lineNumber, 0, textStart, textLength});
	};

	if (line.compositeRuntimeSourceSpans.isEmpty())
	{
		if (line.firstRuntimeLineNumber > 0)
		{
			appendRuntimeSource(line.firstRuntimeLineNumber, 0, line.simpleRuntimePrefixLength,
			                    line.simpleRuntimePrefixLength, line.simpleRuntimeTextLength);
		}
	}
	else
	{
		for (const WorldOutputRenderModel::RuntimeSourceSpan &source : line.compositeRuntimeSourceSpans)
		{
			appendRuntimeSource(source.lineNumber, source.prefixStart, source.prefixLength, source.textStart,
			                    source.textLength);
		}
	}

	const bool includesPartialOutput =
	    m_nativeRenderModel->m_nativePartialRenderLineApplied && lineIndex == sizeToInt(lines.size()) - 1;
	if (includesPartialOutput)
	{
		const int renderStart =
		    m_nativeRenderModel->m_nativePartialRenderLineAppended
		        ? 0
		        : sizeToInt(line.text.size()) -
		              sizeToInt(m_nativeRenderModel->m_nativePartialRenderLineText.size());
		fragments.push_back({NativeOutputSourceFragmentKind::PartialOutput, 0,
		                     m_nativeRenderModel->m_nativePartialRenderLineSourceRevision, renderStart,
		                     sizeToInt(m_nativeRenderModel->m_nativePartialRenderLineText.size())});
	}
	return fragments;
}

WorldView::NativeOutputSourceAnchor WorldView::captureNativeOutputSourceAnchor(
    const NativeOutputRenderLines &lines, const NativeOutputPosition &position,
    const bool preferPreviousFragment, const NativeOutputSourceAnchorGravity gravity) const
{
	if (position.line < 0 || position.line >= sizeToInt(lines.size()))
		return {};

	const NativeOutputRenderLine &line  = lines.at(position.line);
	const auto                   &spans = line.compositeRuntimeSourceSpans;
	const auto reachesColumn            = [column = position.column, preferPreviousFragment](const int end)
	{ return preferPreviousFragment ? end >= column : end > column; };
	WorldOutputRenderModel::RuntimeSourceSpan span{
	    line.firstRuntimeLineNumber, 0, line.simpleRuntimePrefixLength, line.simpleRuntimePrefixLength,
	    line.simpleRuntimeTextLength};
	if (!spans.isEmpty())
	{
		// Spans are ordered by their rendered offsets. Runtime line numbers can be out of order.
		const auto matching = std::ranges::partition_point(
		    spans, [&reachesColumn](const auto &candidate)
		    { return !reachesColumn(candidate.textStart + candidate.textLength); });
		span = matching != spans.cend() ? *matching : spans.constLast();
	}

	NativeOutputSourceFragment fragment;
	const bool                 hasPartial =
	    m_nativeRenderModel->m_nativePartialRenderLineApplied && position.line == lines.size() - 1;
	if (hasPartial && (span.lineNumber <= 0 || !reachesColumn(span.textStart + span.textLength)))
	{
		const int length = sizeToInt(m_nativeRenderModel->m_nativePartialRenderLineText.size());
		fragment         = {NativeOutputSourceFragmentKind::PartialOutput, 0,
		                    m_nativeRenderModel->m_nativePartialRenderLineSourceRevision,
		                    sizeToInt(line.text.size()) - length, length};
	}
	else if (span.lineNumber > 0)
	{
		if (span.prefixLength > 0 && reachesColumn(span.prefixStart + span.prefixLength))
			fragment = {NativeOutputSourceFragmentKind::RuntimeLinePrefix, span.lineNumber, 0,
			            span.prefixStart, span.prefixLength};
		else
			fragment = {NativeOutputSourceFragmentKind::RuntimeLine, span.lineNumber, 0, span.textStart,
			            span.textLength};
	}
	else
		return {};

	if (position.column < fragment.renderStart ||
	    position.column > fragment.renderStart + fragment.renderLength)
		return {};
	return {fragment.kind,
	        fragment.lineNumber,
	        fragment.partialRevision,
	        position.column - fragment.renderStart,
	        gravity,
	        line.text.mid(fragment.renderStart, fragment.renderLength),
	        true};
}

bool WorldView::resolveNativeOutputSourceAnchor(
    NativeOutputSourceAnchor &anchor, const NativeOutputRenderLines &lines, const int expectedLineIndex,
    const int candidateFirstLine, const int candidateLastLineExclusive, NativeOutputPosition &position,
    QHash<int, QVector<NativeOutputSourceFragment>> *fragmentCache) const
{
	if (!anchor.valid || lines.isEmpty())
		return false;

	auto resolveInLine = [this, &anchor, &lines, &position, fragmentCache](const int lineIndex)
	{
		if (lineIndex < 0 || lineIndex >= sizeToInt(lines.size()) ||
		    (anchor.kind != NativeOutputSourceFragmentKind::PartialOutput &&
		     !nativeRuntimeLineRangeContains(lines.at(lineIndex), anchor.lineNumber)))
		{
			return false;
		}
		const QVector<NativeOutputSourceFragment> *fragments;
		QVector<NativeOutputSourceFragment>        localFragments;
		if (fragmentCache)
		{
			auto cached = fragmentCache->find(lineIndex);
			if (cached == fragmentCache->end())
				cached = fragmentCache->insert(lineIndex, nativeOutputSourceFragments(lines, lineIndex));
			fragments = &cached.value();
		}
		else
		{
			localFragments = nativeOutputSourceFragments(lines, lineIndex);
			fragments      = &localFragments;
		}
		const auto fragment =
		    std::ranges::find_if(*fragments,
			                     [&anchor](const NativeOutputSourceFragment &candidate)
			                     {
			                         if (candidate.kind != anchor.kind)
				                         return false;
			                         return anchor.kind == NativeOutputSourceFragmentKind::PartialOutput
			                                    ? candidate.partialRevision == anchor.partialRevision
												: candidate.lineNumber == anchor.lineNumber;
		                         });
		if (fragment == fragments->cend())
			return false;

		const QString &oldText = anchor.fragmentSnapshot;
		const QString  newText = lines.at(lineIndex).text.mid(fragment->renderStart, fragment->renderLength);
		const int      oldSize = sizeToInt(oldText.size());
		const int      newSize = sizeToInt(newText.size());
		const int      oldOffset = qBound(0, anchor.fragmentOffset, oldSize);
		if (oldText == newText)
		{
			position.line   = lineIndex;
			position.column = fragment->renderStart + qBound(0, oldOffset, newSize);
			return true;
		}
		int       commonPrefix = 0;
		const int sharedSize   = qMin(oldSize, newSize);
		while (commonPrefix < sharedSize && oldText.at(commonPrefix) == newText.at(commonPrefix))
			++commonPrefix;
		int       commonSuffix                = 0;
		const int maximumNonOverlappingSuffix = sharedSize - commonPrefix;
		while (commonSuffix < maximumNonOverlappingSuffix &&
		       oldText.at(oldSize - commonSuffix - 1) == newText.at(newSize - commonSuffix - 1))
		{
			++commonSuffix;
		}

		const int oldChangeEnd = oldSize - commonSuffix;
		const int newChangeEnd = newSize - commonSuffix;
		int       mappedOffset =
		    anchor.gravity == NativeOutputSourceAnchorGravity::Right ? newChangeEnd : commonPrefix;
		if (oldOffset < commonPrefix)
			mappedOffset = oldOffset;
		else if (oldOffset > oldChangeEnd)
			mappedOffset = newSize - (oldSize - oldOffset);
		else if (commonPrefix != oldChangeEnd)
		{
			if (oldOffset == commonPrefix)
				mappedOffset = commonPrefix;
			else if (oldOffset == oldChangeEnd)
				mappedOffset = newChangeEnd;
		}

		anchor.fragmentOffset   = qBound(0, mappedOffset, newSize);
		anchor.fragmentSnapshot = newText;
		position.line           = lineIndex;
		position.column         = fragment->renderStart + anchor.fragmentOffset;
		return true;
	};

	if (resolveInLine(expectedLineIndex))
		return true;
	const int firstLine = qBound(0, candidateFirstLine, sizeToInt(lines.size()));
	const int lastLine  = qBound(firstLine, candidateLastLineExclusive, sizeToInt(lines.size()));
	for (int lineIndex = firstLine; lineIndex < lastLine; ++lineIndex)
	{
		if (lineIndex != expectedLineIndex && resolveInLine(lineIndex))
			return true;
	}
	return false;
}

WorldView::NativeOutputSelectionResolveResult
WorldView::resolveNativeOutputSelectionStateForLines(const NativeOutputRenderLines &lines,
                                                     NativeOutputSelectionState    &selection) const
{
	return resolveNativeOutputSelectionStateForLines(
	    lines, m_outputProjectionState ? m_outputProjectionState->selection : m_nativeOutputSelection,
	    selection);
}

WorldView::NativeOutputSelectionResolveResult
WorldView::resolveNativeOutputSelectionStateForLines(const NativeOutputRenderLines    &lines,
                                                     const NativeOutputSelectionState &source,
                                                     NativeOutputSelectionState       &selection) const
{
	selection = source;
	if (!selection.hasSelection && !selection.dragging)
		return NativeOutputSelectionResolveResult::Unmapped;
	if (lines.isEmpty())
		return NativeOutputSelectionResolveResult::Unmapped;
	const bool anchorWasLogicalStart =
	    selection.anchor.line < selection.cursor.line || (selection.anchor.line == selection.cursor.line &&
		                                                  selection.anchor.column <= selection.cursor.column);

	if (selection.usesPendingOutputCoordinates ||
	    selection.renderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
	{
		selection.anchorSourceResolutionPending = true;
		selection.cursorSourceResolutionPending = true;
	}
	const bool needsRemap = selection.anchorSourceResolutionPending ||
	                        selection.cursorSourceResolutionPending ||
	                        selection.renderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	if (needsRemap)
	{
		QHash<int, QVector<NativeOutputSourceFragment>> fragmentCache;
		auto resolvePosition = [this, &lines, &fragmentCache](NativeOutputPosition     &position,
		                                                      NativeOutputSourceAnchor &sourceAnchor,
		                                                      const NativeOutputPositionIdentity &identity,
		                                                      const bool sourceResolutionPending)
		{
			if (sourceResolutionPending && sourceAnchor.valid)
			{
				const int expectedLine = position.line;
				if (resolveNativeOutputSourceAnchor(sourceAnchor, lines, expectedLine, 0,
				                                    sizeToInt(lines.size()), position, &fragmentCache))
				{
					return true;
				}
				return false;
			}
			return remapNativeOutputPosition(position, identity, lines, position.line);
		};
		if (!resolvePosition(selection.anchor, selection.anchorSource, selection.anchorIdentity,
		                     selection.anchorSourceResolutionPending) ||
		    !resolvePosition(selection.cursor, selection.cursorSource, selection.cursorIdentity,
		                     selection.cursorSourceResolutionPending))
		{
			return NativeOutputSelectionResolveResult::Unmapped;
		}
		selection.anchorSourceResolutionPending = false;
		selection.cursorSourceResolutionPending = false;
	}

	const int maxLine       = sizeToInt(lines.size()) - 1;
	auto      clampPosition = [&lines, maxLine](NativeOutputPosition &position)
	{
		position.line    = qBound(0, position.line, maxLine);
		const int maxCol = sizeToInt(lines.at(position.line).text.size());
		position.column  = qBound(0, position.column, maxCol);
	};
	clampPosition(selection.anchor);
	clampPosition(selection.cursor);
	const bool endpointsCrossed = anchorWasLogicalStart
	                                  ? selection.anchor.line > selection.cursor.line ||
	                                        (selection.anchor.line == selection.cursor.line &&
	                                         selection.anchor.column > selection.cursor.column)
	                                  : selection.cursor.line > selection.anchor.line ||
	                                        (selection.cursor.line == selection.anchor.line &&
	                                         selection.cursor.column > selection.anchor.column);
	if (needsRemap && endpointsCrossed)
	{
		if (anchorWasLogicalStart)
			selection.cursor = selection.anchor;
		else
			selection.anchor = selection.cursor;
	}

	NativeOutputPosition start = selection.anchor;
	NativeOutputPosition end   = selection.cursor;
	if (start.line > end.line || (start.line == end.line && start.column > end.column))
		qSwap(start, end);

	selection.start                        = start;
	selection.end                          = end;
	selection.hasSelection                 = start.line != end.line || start.column != end.column;
	selection.anchorIdentity               = nativeOutputIdentityForPosition(lines, selection.anchor);
	selection.cursorIdentity               = nativeOutputIdentityForPosition(lines, selection.cursor);
	selection.renderRevision               = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	selection.usesPendingOutputCoordinates = m_outputProjectionActive;
	return selection.hasSelection ? NativeOutputSelectionResolveResult::MappedSelection
	                              : NativeOutputSelectionResolveResult::MappedCollapsed;
}

void WorldView::applyPendingNativeSelectionRenderDelta(const NativeOutputRenderLines &lines)
{
	const int  trimCount = m_nativeSelectionPendingHeadTrimLines;
	const bool revisionChanged =
	    m_nativeOutputSelection.renderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	const bool sourceResolutionPending = m_nativeOutputSelection.anchorSourceResolutionPending ||
	                                     m_nativeOutputSelection.cursorSourceResolutionPending ||
	                                     m_nativeOutputSelection.usesPendingOutputCoordinates;
	if (trimCount <= 0 && !revisionChanged && !sourceResolutionPending)
		return;

	if (!m_nativeOutputSelection.hasSelection && !m_nativeOutputSelection.dragging)
	{
		m_nativeSelectionPendingHeadTrimLines = 0;
		return;
	}
	if (lines.isEmpty())
	{
		if (m_runtimeOutputMutationBatchDepth > 0)
			return;
		clearNativeOutputSelection(true, true);
		return;
	}

	NativeOutputSelectionState               resolvedSelection;
	const NativeOutputSelectionResolveResult resolveResult =
	    resolveNativeOutputSelectionStateForLines(lines, resolvedSelection);
	if (resolveResult == NativeOutputSelectionResolveResult::Unmapped)
	{
		if (m_runtimeOutputMutationBatchDepth > 0)
			return;
		clearNativeOutputSelection(true, true);
		return;
	}

	const bool  hadSelection              = m_nativeOutputSelection.hasSelection;
	const QRect oldPaneRect               = nativeOutputSelectionRepaintRect(m_nativeOutputSelection);
	m_nativeOutputSelection               = resolvedSelection;
	m_nativeSelectionPendingHeadTrimLines = 0;
	if (resolveResult == NativeOutputSelectionResolveResult::MappedSelection)
	{
		QRect repaintRect = oldPaneRect;
		appendValidRepaintRect(repaintRect, nativeOutputSelectionRepaintRect(resolvedSelection));
		if (repaintRect.isValid())
			requestNativeOutputRepaint(repaintRect);
		applyResolvedOutputSelection(true, resolvedSelection.start.line + 1,
		                             resolvedSelection.start.column + 1, resolvedSelection.end.line + 1,
		                             resolvedSelection.end.column + 1, false);
	}
	else
	{
		if (oldPaneRect.isValid())
			requestNativeOutputRepaint(oldPaneRect);
		clearAccessibleOutputSelectionReviewState();
		if (hadSelection)
			notifyAccessibleOutputSelectionCleared();
		applyResolvedOutputSelection(false, 0, 0, 0, 0, false);
	}
}

void WorldView::clearNativeSelectionIfSourceViewportMissing(const WrapTextBrowser *const view)
{
	if (!view || !m_nativeOutputSelection.hasSelection || m_nativeOutputSelection.sourceView != view)
		return;
	if (!view->viewport())
	{
		clearNativeOutputSelection(true);
		return;
	}
}

void WorldView::setNativeOutputSelection(const WrapTextBrowser      *sourceView,
                                         const NativeOutputPosition &anchor,
                                         const NativeOutputPosition &cursor, const bool dragging)
{
	if (!m_outputProjectionActive && !dragging)
		m_selectionAutoScrollTimer->stop();
	NativeOutputSelectionState &selection =
	    m_outputProjectionState ? m_outputProjectionState->selection : m_nativeOutputSelection;
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty() || !sourceView)
	{
		clearNativeOutputSelection(true);
		return;
	}
	auto clampLineColumn = [&lines](int line, int column, int *clampedLine = nullptr)
	{
		const int boundedLine = qBound(0, line, sizeToInt(lines.size()) - 1);
		if (clampedLine)
			*clampedLine = boundedLine;
		const int maxColumn = sizeToInt(lines.at(boundedLine).text.size());
		return qBound(0, column, maxColumn);
	};

	NativeOutputSelectionState previousSelection = selection;
	if (m_nativeSelectionPendingHeadTrimLines > 0 ||
	    previousSelection.renderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision ||
	    previousSelection.anchorSourceResolutionPending || previousSelection.cursorSourceResolutionPending)
	{
		NativeOutputSelectionState resolvedSelection;
		if (resolveNativeOutputSelectionStateForLines(lines, resolvedSelection) !=
		    NativeOutputSelectionResolveResult::Unmapped)
		{
			previousSelection = std::move(resolvedSelection);
		}
		else
			previousSelection = {};
	}
	if (!m_outputProjectionActive)
		m_nativeSelectionPendingHeadTrimLines = 0;
	int                  anchorLine = anchor.line;
	int                  cursorLine = cursor.line;
	int                  anchorCol  = clampLineColumn(anchorLine, anchor.column, &anchorLine);
	int                  cursorCol  = clampLineColumn(cursorLine, cursor.column, &cursorLine);

	NativeOutputPosition start{anchorLine, anchorCol};
	NativeOutputPosition end{cursorLine, cursorCol};
	if (start.line > end.line || (start.line == end.line && start.column > end.column))
		qSwap(start, end);

	const bool hasSelection = start.line != end.line || start.column != end.column;
	const bool changed =
	    previousSelection.hasSelection != hasSelection || previousSelection.dragging != dragging ||
	    previousSelection.sourceView != sourceView || previousSelection.anchor.line != anchorLine ||
	    previousSelection.anchor.column != anchorCol || previousSelection.cursor.line != cursorLine ||
	    previousSelection.cursor.column != cursorCol || previousSelection.start.line != start.line ||
	    previousSelection.start.column != start.column || previousSelection.end.line != end.line ||
	    previousSelection.end.column != end.column;
	if (!changed)
	{
		selection = std::move(previousSelection);
		return;
	}

	selection.hasSelection   = hasSelection;
	selection.dragging       = dragging;
	selection.sourceView     = const_cast<WrapTextBrowser *>(sourceView);
	selection.anchor         = {anchorLine, anchorCol};
	selection.cursor         = {cursorLine, cursorCol};
	selection.start          = start;
	selection.end            = end;
	selection.anchorIdentity = nativeOutputIdentityForPosition(lines, selection.anchor);
	selection.cursorIdentity = nativeOutputIdentityForPosition(lines, selection.cursor);
	const bool anchorIsStart =
	    anchorLine < cursorLine || (anchorLine == cursorLine && anchorCol <= cursorCol);
	selection.anchorSource = captureNativeOutputSourceAnchor(
	    lines, selection.anchor, !anchorIsStart,
	    anchorIsStart ? NativeOutputSourceAnchorGravity::Right : NativeOutputSourceAnchorGravity::Left);
	selection.cursorSource = captureNativeOutputSourceAnchor(
	    lines, selection.cursor, anchorIsStart,
	    anchorIsStart ? NativeOutputSourceAnchorGravity::Left : NativeOutputSourceAnchorGravity::Right);
	selection.anchorSourceResolutionPending = false;
	selection.cursorSourceResolutionPending = false;
	selection.renderRevision                = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	selection.usesPendingOutputCoordinates  = m_outputProjectionActive;
	if (!m_outputProjectionActive)
	{
		if (hasSelection)
			m_lastOutputSelectionView = const_cast<WrapTextBrowser *>(sourceView);
		else if (m_lastOutputSelectionView == sourceView)
			m_lastOutputSelectionView = nullptr;
		publishNativeOutputSelectionChange(previousSelection);
	}
}

void WorldView::publishNativeOutputSelectionChange(const NativeOutputSelectionState &previousSelection)
{
	if (m_outputKeyboardReview && m_outputKeyboardReview->pendingFind)
		m_outputKeyboardReview.reset();
	QRect repaintRect = nativeOutputSelectionRepaintRect(previousSelection);
	appendValidRepaintRect(repaintRect, nativeOutputSelectionRepaintRect(m_nativeOutputSelection));
	if (repaintRect.isValid())
		requestNativeOutputRepaint(repaintRect);
	if (m_nativeOutputSelection.hasSelection)
		applyResolvedOutputSelection(
		    true, m_nativeOutputSelection.start.line + 1, m_nativeOutputSelection.start.column + 1,
		    m_nativeOutputSelection.end.line + 1, m_nativeOutputSelection.end.column + 1);
	else
	{
		const bool hadSelection = previousSelection.hasSelection;
		clearAccessibleOutputSelectionReviewState();
		if (hadSelection)
			notifyAccessibleOutputSelectionCleared();
		applyResolvedOutputSelection(false, 0, 0, 0, 0);
	}
}

bool WorldView::nativeOutputSelectionBounds(int &startLine, int &startColumn, int &endLine,
                                            int &endColumn) const
{
	startLine   = 0;
	startColumn = 0;
	endLine     = 0;
	endColumn   = 0;

	NativeOutputSelectionState selection = m_nativeOutputSelection;
	if (selection.hasSelection || selection.dragging)
	{
		const NativeOutputRenderLines &lines = nativeOutputRenderLines();
		const bool                     needsRemap =
		    m_nativeSelectionPendingHeadTrimLines > 0 ||
		    selection.renderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision ||
		    selection.anchorSourceResolutionPending || selection.cursorSourceResolutionPending;
		if (needsRemap)
		{
			if (resolveNativeOutputSelectionStateForLines(lines, selection) !=
			    NativeOutputSelectionResolveResult::MappedSelection)
				return false;
		}
	}
	if (!selection.hasSelection)
		return false;
	if (!m_hasOutputSelection)
		return false;

	startLine   = selection.start.line + 1;
	startColumn = selection.start.column + 1;
	endLine     = selection.end.line + 1;
	endColumn   = selection.end.column + 1;
	return true;
}

QString WorldView::nativeOutputSelectionText() const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return {};

	NativeOutputSelectionState selection;
	if (resolveNativeOutputSelectionStateForLines(lines, selection) !=
	    NativeOutputSelectionResolveResult::MappedSelection)
		return {};
	QString   text;
	const int startLine   = selection.start.line + 1;
	const int startColumn = selection.start.column + 1;
	const int endLine     = selection.end.line + 1;
	const int endColumn   = selection.end.column + 1;
	for (int lineIndex = startLine - 1; lineIndex <= endLine - 1 && lineIndex < lines.size(); ++lineIndex)
	{
		const NativeOutputRenderLine &line = lines.at(lineIndex);
		const int                     size = sizeToInt(line.text.size());
		const int from = (lineIndex == startLine - 1) ? qBound(0, startColumn - 1, size) : 0;
		const int to   = (lineIndex == endLine - 1) ? qBound(0, endColumn - 1, size) : size;
		if (to > from)
			text += line.text.mid(from, to - from);
		if (lineIndex < endLine - 1)
			text += QLatin1Char('\n');
	}
	return text;
}

QString WorldView::nativeOutputSelectionHtml() const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return {};

	NativeOutputSelectionState selection;
	if (resolveNativeOutputSelectionStateForLines(lines, selection) !=
	    NativeOutputSelectionResolveResult::MappedSelection)
		return {};
	const int startLine   = selection.start.line + 1;
	const int startColumn = selection.start.column + 1;
	const int endLine     = selection.end.line + 1;
	const int endColumn   = selection.end.column + 1;

	QColor    defaultTextColour = m_outputTextColour;
	if (!defaultTextColour.isValid())
		defaultTextColour =
		    m_output ? m_output->palette().color(QPalette::Text) : palette().color(QPalette::Text);

	QString html;
	for (int lineIndex = startLine - 1; lineIndex <= endLine - 1 && lineIndex < lines.size(); ++lineIndex)
	{
		if (!html.isEmpty())
			html += QStringLiteral("<br>");

		const NativeOutputRenderLine &line     = lines.at(lineIndex);
		const int                     textSize = sizeToInt(line.text.size());
		const int lineStart = (lineIndex == startLine - 1) ? qBound(0, startColumn - 1, textSize) : 0;
		const int lineEnd   = (lineIndex == endLine - 1) ? qBound(0, endColumn - 1, textSize) : textSize;
		if (lineEnd <= lineStart)
			continue;

		if (line.spans.isEmpty())
		{
			html += line.text.mid(lineStart, lineEnd - lineStart).toHtmlEscaped();
			continue;
		}

		int offset = 0;
		for (const WorldRuntime::StyleSpan &span : line.spans)
		{
			const int rawLength = qMax(0, span.length);
			if (rawLength <= 0)
				continue;
			const int spanStart = offset;
			const int spanEnd   = qMin(textSize, offset + rawLength);
			offset              = spanEnd;
			if (spanEnd <= lineStart)
				continue;
			if (spanStart >= lineEnd)
				break;

			const int selectStart = qMax(spanStart, lineStart);
			const int selectEnd   = qMin(spanEnd, lineEnd);
			if (selectEnd <= selectStart)
				continue;
			const QString segment = line.text.mid(selectStart, selectEnd - selectStart).toHtmlEscaped();
			const QString style   = htmlStyleForSpan(
			    span, defaultTextColour, m_useCustomLinkColour, m_hyperlinkColour, m_showBold, m_showItalic,
			    m_showUnderline, m_alternativeInverse, m_underlineHyperlinks);
			if (style.isEmpty())
				html += segment;
			else
				html += QStringLiteral("<span style=\"%1\">%2</span>").arg(style, segment);
		}

		if (offset < lineEnd)
		{
			const int from = qMax(offset, lineStart);
			if (lineEnd > from)
				html += line.text.mid(from, lineEnd - from).toHtmlEscaped();
		}
	}

	return html;
}

void WorldView::scheduleHyperlinkActivation(const QString &href)
{
	if (!m_hyperlinkActivationTimer || href.isEmpty())
		return;

	m_pendingHyperlinkActivationHref = href;
	const int doubleClickInterval =
	    QGuiApplication::styleHints() ? QGuiApplication::styleHints()->mouseDoubleClickInterval() : 0;
	m_hyperlinkActivationTimer->start(qMax(0, doubleClickInterval));
}

void WorldView::dispatchPendingHyperlinkActivation()
{
	if (m_hyperlinkActivationTimer)
		m_hyperlinkActivationTimer->stop();
	const QString href = m_pendingHyperlinkActivationHref;
	m_pendingHyperlinkActivationHref.clear();
	if (href.isEmpty() || !m_commandInteractionEnabled || m_destroying)
		return;
	emit hyperlinkActivated(href);
}

void WorldView::cancelPendingHyperlinkActivation()
{
	if (m_hyperlinkActivationTimer)
		m_hyperlinkActivationTimer->stop();
	m_pendingHyperlinkActivationHref.clear();
}

bool WorldView::handleNativeOutputMouseEvent(const QEvent *event, const QWidget *watched)
{
	if (!nativeOutputInteractionActive() || !event)
		return false;

	WrapTextBrowser *sourceView = nullptr;
	if (watched == m_output || watched == (m_output ? m_output->viewport() : nullptr))
		sourceView = m_output;
	else if (watched == m_liveOutput || watched == (m_liveOutput ? m_liveOutput->viewport() : nullptr))
		sourceView = m_liveOutput;
	if (!sourceView || !sourceView->viewport())
		return false;
	if (sourceView == m_liveOutput &&
	    (!m_scrollbackSplitActive || !m_liveOutput || !m_liveOutput->isVisible()))
		return false;

	auto cacheWordUnderMouse = [this](const NativeOutputPosition &position, const bool textHit)
	{
		if (!m_commandInteractionEnabled || !m_runtime)
			return;
		m_runtime->setWordUnderMenu(textHit ? wordAtNativeOutputPosition(position) : QString(), true);
	};

	switch (event->type())
	{
	case QEvent::MouseButtonPress:
	{
		const auto *mouseEvent = dynamic_cast<const QMouseEvent *>(event);
		if (!mouseEvent || mouseEvent->button() != Qt::LeftButton)
			return false;
		m_selectionAutoScrollTimer->stop();
		const bool createdDoubleClick = mouseEvent->flags().testFlag(Qt::MouseEventCreatedDoubleClick);
		if (createdDoubleClick)
		{
			cancelPendingHyperlinkActivation();
		}
		else if (!m_pendingHyperlinkActivationHref.isEmpty())
		{
			const QPointer<WorldView> guard(this);
			dispatchPendingHyperlinkActivation();
			if (!guard)
				return true;
		}
		const QStyleHints *styleHints = QGuiApplication::styleHints();
		const QPoint       tripleClickDelta =
		    mouseEvent->globalPosition().toPoint() - m_nativeOutputTripleClickGlobalPosition;
		const qint64 tripleClickDistance =
		    qAbs(static_cast<qint64>(tripleClickDelta.x())) + qAbs(static_cast<qint64>(tripleClickDelta.y()));
		const bool tripleClick =
		    m_nativeOutputTripleClickTimer.isValid() && m_nativeOutputTripleClickView == sourceView &&
		    styleHints &&
		    m_nativeOutputTripleClickTimer.elapsed() <= qMax(0, styleHints->mouseDoubleClickInterval()) &&
		    tripleClickDistance <= qMax(0, styleHints->mouseDoubleClickDistance());
		m_nativeOutputTripleClickTimer.invalidate();
		m_nativeOutputTripleClickView           = nullptr;
		m_nativeOutputTripleClickGlobalPosition = {};

		NativeOutputPosition position;
		bool                 textHit = false;
		if (!nativeOutputHitTest(sourceView, mouseEvent->position().toPoint(), position, nullptr, nullptr,
		                         true, false, &textHit))
			return false;
		cacheWordUnderMouse(position, textHit);

		if (tripleClick)
		{
			m_nativeOutputWordSelectionCandidate = {};
			const NativeOutputRenderLines &lines = nativeOutputRenderLines();
			if (position.line < 0 || position.line >= lines.size())
				return false;
			setNativeOutputSelection(sourceView, {position.line, 0},
			                         {position.line, sizeToInt(lines.at(position.line).text.size())}, false);
			return true;
		}

		if (!createdDoubleClick)
		{
			m_nativeOutputWordSelectionCandidate = {};

			NativeOutputPosition           wordStart;
			NativeOutputPosition           wordEnd;
			NativeOutputSelectionState     resolvedSelection;
			const NativeOutputRenderLines &lines = nativeOutputRenderLines();
			if (nativeOutputWordRange(position, wordStart, wordEnd) &&
			    resolveNativeOutputSelectionStateForLines(lines, resolvedSelection) ==
			        NativeOutputSelectionResolveResult::MappedSelection &&
			    resolvedSelection.sourceView == sourceView &&
			    resolvedSelection.start.line == wordStart.line &&
			    resolvedSelection.start.column == wordStart.column &&
			    resolvedSelection.end.line == wordEnd.line && resolvedSelection.end.column == wordEnd.column)
			{
				m_nativeOutputWordSelectionCandidate = {
				    true,
				    sourceView,
				    nativeOutputIdentityForPosition(lines, wordStart),
				    wordStart.line,
				    wordStart.column,
				    wordEnd.column,
				    m_nativeRenderModel->m_nativeRenderLineCacheRevision,
				};
			}
		}

		setNativeOutputSelection(sourceView, position, position, true);
		return true;
	}
	case QEvent::MouseMove:
	{
		const auto *mouseEvent = dynamic_cast<const QMouseEvent *>(event);
		if (!mouseEvent)
			return false;
		if (!m_nativeOutputSelection.dragging)
			return false;
		applyPendingNativeSelectionRenderDelta(nativeOutputRenderLines());
		if (!m_nativeOutputSelection.dragging)
			return true;
		if ((mouseEvent->buttons() & Qt::LeftButton) == Qt::NoButton)
		{
			m_selectionAutoScrollTimer->stop();
			m_nativeOutputWordSelectionCandidate = {};
			m_nativeOutputSelection.dragging     = false;
			return false;
		}

		const WrapTextBrowser *selectionSource =
		    m_nativeOutputSelection.sourceView ? m_nativeOutputSelection.sourceView : sourceView;
		if (!selectionSource)
			return false;
		updateNativeOutputSelectionAutoScroll(mouseEvent->globalPosition().toPoint());
		NativeOutputPosition position;
		bool                 textHit = false;
		if (!nativeOutputDragHitTestGlobal(mouseEvent->globalPosition().toPoint(), position, nullptr, nullptr,
		                                   &textHit))
		{
			return true;
		}
		cacheWordUnderMouse(position, textHit);

		m_nativeOutputWordSelectionCandidate = {};
		setNativeOutputSelection(selectionSource, m_nativeOutputSelection.anchor, position, true);
		return true;
	}
	case QEvent::MouseButtonRelease:
	{
		const auto *mouseEvent = dynamic_cast<const QMouseEvent *>(event);
		if (!mouseEvent || mouseEvent->button() != Qt::LeftButton || !m_nativeOutputSelection.dragging)
			return false;
		m_selectionAutoScrollTimer->stop();
		applyPendingNativeSelectionRenderDelta(nativeOutputRenderLines());
		if (!m_nativeOutputSelection.dragging)
			return true;

		const WrapTextBrowser *selectionSource =
		    m_nativeOutputSelection.sourceView ? m_nativeOutputSelection.sourceView : sourceView;
		if (!selectionSource)
			return false;

		NativeOutputPosition position;
		QString              href;
		QString              hint;
		bool                 textHit = false;
		if (!nativeOutputDragHitTestGlobal(mouseEvent->globalPosition().toPoint(), position, &href, &hint,
		                                   &textHit))
		{
			m_nativeOutputSelection.dragging = false;
			return true;
		}
		cacheWordUnderMouse(position, textHit);
		const bool wasClick = m_nativeOutputSelection.anchor.line == position.line &&
		                      m_nativeOutputSelection.anchor.column == position.column;
		setNativeOutputSelection(selectionSource, m_nativeOutputSelection.anchor, position, false);
		if (m_commandInteractionEnabled && wasClick && !href.isEmpty())
			scheduleHyperlinkActivation(href);
		return true;
	}
	case QEvent::MouseButtonDblClick:
	{
		const auto *mouseEvent = dynamic_cast<const QMouseEvent *>(event);
		if (!mouseEvent || mouseEvent->button() != Qt::LeftButton)
			return false;
		cancelPendingHyperlinkActivation();
		m_selectionAutoScrollTimer->stop();
		m_nativeOutputSelection.dragging = false;
		m_nativeOutputTripleClickTimer.invalidate();
		m_nativeOutputTripleClickView           = nullptr;
		m_nativeOutputTripleClickGlobalPosition = {};

		const NativeOutputWordSelectionCandidate wordSelectionCandidate =
		    m_nativeOutputWordSelectionCandidate;
		m_nativeOutputWordSelectionCandidate = {};

		NativeOutputPosition hit;
		bool                 textHit = false;
		if (!nativeOutputHitTest(sourceView, mouseEvent->position().toPoint(), hit, nullptr, nullptr, true,
		                         false, &textHit))
			return false;
		cacheWordUnderMouse(hit, textHit);

		const NativeOutputRenderLines &lines = nativeOutputRenderLines();
		if (hit.line < 0 || hit.line >= lines.size())
			return false;
		m_nativeOutputTripleClickView           = sourceView;
		m_nativeOutputTripleClickGlobalPosition = mouseEvent->globalPosition().toPoint();
		m_nativeOutputTripleClickTimer.start();
		const QString text = lines.at(hit.line).text;
		if (text.isEmpty())
		{
			setNativeOutputSelection(sourceView, hit, hit, false);
			return true;
		}

		NativeOutputPosition wordStart;
		NativeOutputPosition wordEnd;
		if (!nativeOutputWordRange(hit, wordStart, wordEnd))
		{
			const int probe = qBound(0, hit.column, sizeToInt(text.size()) - 1);
			setNativeOutputSelection(sourceView, {hit.line, probe}, {hit.line, probe + 1}, false);
			return true;
		}

		const NativeOutputPositionIdentity currentLineIdentity =
		    nativeOutputIdentityForPosition(lines, wordStart);
		const bool candidateHasIdentity   = wordSelectionCandidate.lineIdentity.lineKey != 0 ||
		                                    wordSelectionCandidate.lineIdentity.firstRuntimeLineNumber > 0 ||
		                                    wordSelectionCandidate.lineIdentity.lastRuntimeLineNumber > 0;
		const bool currentLineHasIdentity = currentLineIdentity.lineKey != 0 ||
		                                    currentLineIdentity.firstRuntimeLineNumber > 0 ||
		                                    currentLineIdentity.lastRuntimeLineNumber > 0;
		const bool sameLine =
		    candidateHasIdentity && currentLineHasIdentity
		        ? wordSelectionCandidate.lineIdentity.lineKey == currentLineIdentity.lineKey &&
		              wordSelectionCandidate.lineIdentity.firstRuntimeLineNumber ==
		                  currentLineIdentity.firstRuntimeLineNumber &&
		              wordSelectionCandidate.lineIdentity.lastRuntimeLineNumber ==
		                  currentLineIdentity.lastRuntimeLineNumber
		        : wordSelectionCandidate.renderRevision ==
		                  m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
		              wordSelectionCandidate.line == wordStart.line;
		const bool selectLine = wordSelectionCandidate.valid &&
		                        wordSelectionCandidate.sourceView == sourceView && sameLine &&
		                        wordSelectionCandidate.startColumn == wordStart.column &&
		                        wordSelectionCandidate.endColumn == wordEnd.column;
		if (selectLine)
		{
			setNativeOutputSelection(sourceView, {hit.line, 0}, {hit.line, sizeToInt(text.size())}, false);
			return true;
		}

		setNativeOutputSelection(sourceView, wordStart, wordEnd, false);
		return true;
	}
	default:
		break;
	}

	return false;
}

void WorldView::paintTextRectangleCompatibilityFrame(QPainter *painter, const QRegion &updateRegion) const
{
	if (!painter || !m_outputStack || !m_runtime)
		return;

	const WorldRuntime::TextRectangleSettings &settings = m_runtime->textRectangle();
	if (!hasConfiguredTextRectangle(settings))
		return;

	const QRect outputRect = m_outputStack->rect();
	if (outputRect.isEmpty())
		return;

	const QRect textRect = outputTextRectangleUnreserved().intersected(outputRect);
	if (textRect.isEmpty())
		return;

	const QRect frameRect = expandedTextRectangleFrame(textRect, settings.borderOffset, outputRect);
	if (frameRect.isEmpty())
		return;

	const QBrush outsideBrush = MiniWindowUtils::makeBrush(settings.outsideFillStyle, settings.borderColour,
	                                                       settings.outsideFillColour);
	if (outsideBrush.style() != Qt::NoBrush)
	{
		painter->save();
		painter->setClipRegion(updateRegion);
		QPainterPath outsidePath;
		outsidePath.setFillRule(Qt::OddEvenFill);
		outsidePath.addRect(outputRect);
		outsidePath.addRect(frameRect);
		painter->fillPath(outsidePath, outsideBrush);
		painter->restore();
	}

	const int borderWidth = effectiveTextRectangleBorderWidth(frameRect, settings.borderWidth);
	if (borderWidth <= 0)
		return;

	const QColor borderColor = MiniWindowUtils::colorFromRefOrTransparent(settings.borderColour);
	if (borderColor.alpha() == 0)
		return;

	painter->save();
	painter->setClipRegion(updateRegion);
	painter->setPen(borderColor);
	painter->setBrush(Qt::NoBrush);
	QRect borderRect = frameRect;
	for (int i = 0; i < borderWidth; ++i)
	{
		if (borderRect.width() <= 0 || borderRect.height() <= 0)
			break;
		painter->drawRect(borderRect.adjusted(0, 0, -1, -1));
		borderRect.adjust(1, 1, -1, -1);
	}
	painter->restore();
}

void WorldView::paintNativeOutputCanvas(QPainter *painter, const QRegion &updateRegion) const
{
	if (!painter || !m_nativeOutputCanvas || !m_output || m_outputProjectionActive)
		return;
	const QRegion damage = (updateRegion.isEmpty() ? QRegion(painter->viewport()) : updateRegion)
	                           .intersected(painter->viewport());
	if (damage.isEmpty())
		return;
	prepareNativeOutputPaintPlan();
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (m_nativeOutputScrollBlitPending && m_nativeOutputScrollBlitTargetState.renderRevision !=
	                                           m_nativeRenderModel->m_nativeRenderLineCacheRevision)
		requestNativeOutputRepaint();

	if (!m_nativeOutputScrollBlitPending && m_nativePrimaryPaintState.valid &&
	    m_nativePrimaryPaintState.renderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
		clearNativeOutputScrollBlitState();
	QRegion panes(nativeOutputPaneRect(m_output));
	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
		panes += nativeOutputPaneRect(m_liveOutput);
	const bool textOccluded =
	    !panes.isEmpty() && panes.intersected(m_nativeOutputPaintPlan.baseVisible).isEmpty();
	if (textOccluded)
		syncNativeOutputScrollBarsFromLayout(lines, true);
	const bool    stagedAll = m_nativeOutputRepaintAll;
	const QRegion stagedDamage =
	    m_nativeOutputPaintPlan.baseVisible.united(m_pendingMiniWindowOverlayDirtyRegion);
	const quint64        bindingGeneration = m_nativeOutputPresentationBindingGeneration;
	const quint64        renderRevision    = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
	QScopedValueRollback composing(m_nativeOutputCompositionActive, true);
	const QRegion        baseDamage = damage.intersected(m_nativeOutputPaintPlan.baseVisible);
	if (!baseDamage.isEmpty())
		paintNativeOutputTextCanvas(painter, baseDamage);
	if (textOccluded && m_fadeTimer)
		m_fadeTimer->stop();
	paintMiniWindows(painter, false, damage);
	miniWindowLayerPainted(true, damage);
	miniWindowLayerPainted(false, damage);
	completeNativeOutputScrollBlitPaint(damage);
	if (bindingGeneration == m_nativeOutputPresentationBindingGeneration &&
	    renderRevision == m_nativeRenderModel->m_nativeRenderLineCacheRevision &&
	    m_nativeOutputPaintPlan.state.clientSize == m_outputStack->size())
	{
		m_nativeOutputRepaintRegion -= damage;
		if (stagedAll && stagedDamage.subtracted(damage).isEmpty())
			m_nativeOutputRepaintAll = false;
	}

	if (m_nativeOutputScrollBlitPending)
		return;
	const auto confirmPane = [&](const WrapTextBrowser *view)
	{
		if (!view || !view->isVisible())
			return;
		const QRect pane = nativeOutputPaneRect(view);
		if (pane.isEmpty() ||
		    !QRegion(pane).subtracted(m_nativeOutputPaintPlan.foregroundOpaque).subtracted(damage).isEmpty())
			return;
		const QScrollBar *bar = view->verticalScrollBar();
		refreshNativeOutputPanePaintStateFromLayout(view, pane, bar ? bar->value() : 0,
		                                            bar ? bar->maximum() : 0, lines);
	};
	confirmPane(m_output);
	if (m_scrollbackSplitActive)
		confirmPane(m_liveOutput);
}

void WorldView::paintNativeOutputTextCanvas(QPainter *painter, const QRegion &updateRegion) const
{
	if (!painter || !m_nativeOutputCanvas || !m_output)
		return;
	const QRect   viewportRect = painter->viewport();
	const QRegion clippedUpdateRegion =
	    (updateRegion.isEmpty() ? QRegion(viewportRect) : updateRegion).intersected(viewportRect);
	if (clippedUpdateRegion.isEmpty())
		return;

	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	const QRegion backgroundDamage = clippedUpdateRegion.subtracted(m_nativeOutputPaintPlan.underlayOpaque);
	if (!backgroundDamage.isEmpty())
		paintNativeOutputBackground(painter, backgroundDamage);
	paintMiniWindows(painter, true, clippedUpdateRegion);

	const bool diagnosticsEnabled = nativeCanvasDiagnosticsEnabled();
	if (diagnosticsEnabled)
	{
		QStringList tailLines;
		const int   tailStart = qMax(0, sizeToInt(lines.size()) - 8);
		tailLines.reserve(sizeToInt(lines.size()) - tailStart);
		const int lineCount = sizeToInt(lines.size());
		for (int i = tailStart; i < lineCount; ++i)
			tailLines.push_back(lines.at(i).text);
		m_nativeOutputCanvas->setProperty("qmud_native_plain_line_count", lines.size());
		m_nativeOutputCanvas->setProperty("qmud_native_plain_last_line",
		                                  lines.isEmpty() ? QString() : lines.constLast().text);
		m_nativeOutputCanvas->setProperty("qmud_native_plain_tail_lines", tailLines);
		m_nativeOutputCanvas->setProperty("qmud_native_visual_row_count", 0);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_full_rebuilds", m_nativeRenderCacheFullRebuilds);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_soft_rebuilds", m_nativeRenderCacheSoftRebuilds);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_incremental_updates",
		                                  m_nativeRenderCacheIncrementalUpdates);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_trim_drops", m_nativeRenderCacheTrimDrops);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_rebuild_reason_cache_invalid",
		                                  m_nativeRenderCacheRebuildReasonCacheInvalid);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_rebuild_reason_runtime_disjoint",
		                                  m_nativeRenderCacheRebuildReasonRuntimeDisjoint);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_rebuild_reason_noncontig_no_overlap",
		                                  m_nativeRenderCacheRebuildReasonNonContigNoOverlap);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_rebuild_reason_restitch_failure",
		                                  m_nativeRenderCacheRebuildReasonRestitchFailure);
		m_nativeOutputCanvas->setProperty("qmud_native_cache_rebuild_reason_append_index",
		                                  m_nativeRenderCacheRebuildReasonAppendIndex);
		m_nativeOutputCanvas->setProperty("qmud_native_render_cache_revision",
		                                  m_nativeRenderModel->m_nativeRenderLineCacheRevision);
		m_nativeOutputCanvas->setProperty("qmud_native_layout_cache_resets", m_nativeLayoutCacheResets);
		m_nativeOutputCanvas->setProperty("qmud_native_layout_row_measurements",
		                                  m_nativeLayoutRowMeasurements);
	}
	if (lines.isEmpty())
		return;

	struct RenderPane
	{
			QRect            textRect;
			int              scrollY{0};
			int              scrollMax{0};
			WrapTextBrowser *view{nullptr};
	};
	QVector<RenderPane> panes;
	panes.reserve(2);

	QRect primaryTextRect = nativeOutputPaneRect(m_output);
	if (primaryTextRect.isEmpty())
		primaryTextRect = outputTextRectangle();
	if (!primaryTextRect.isEmpty())
	{
		const int primaryScrollY = qMax(0, outputScrollPosition());
		const int primaryScrollMax =
		    m_output && m_output->verticalScrollBar() ? qMax(0, m_output->verticalScrollBar()->maximum()) : 0;
		panes.push_back({primaryTextRect, primaryScrollY, primaryScrollMax, m_output});
	}

	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
	{
		const QRect liveTextRect = nativeOutputPaneRect(m_liveOutput);
		if (!liveTextRect.isEmpty())
		{
			const int liveScrollY =
			    m_liveOutput->verticalScrollBar() ? qMax(0, m_liveOutput->verticalScrollBar()->value()) : 0;
			const int liveScrollMax =
			    m_liveOutput->verticalScrollBar() ? qMax(0, m_liveOutput->verticalScrollBar()->maximum()) : 0;
			panes.push_back({liveTextRect, liveScrollY, liveScrollMax, m_liveOutput});
		}
	}

	QRect dividerRect;
	if (m_scrollbackSplitActive && m_outputSplitter && m_liveOutput && m_liveOutput->isVisible())
	{
		if (QSplitterHandle *const handle = m_outputSplitter->handle(1); handle && handle->isVisible())
		{
			const QRect handleRect(m_nativeOutputCanvas->mapFromGlobal(handle->mapToGlobal(QPoint(0, 0))),
			                       handle->size());
			const int   dividerHeight = qMin(m_splitViewDividerWidth, handleRect.height());
			dividerRect               = handleRect;
			dividerRect.setTop(handleRect.top() + ((handleRect.height() - dividerHeight) / 2));
			dividerRect.setHeight(dividerHeight);
		}
	}

	if (panes.isEmpty())
		return;
	const bool hasClippedPane =
	    std::ranges::any_of(panes, [&clippedUpdateRegion](const RenderPane &pane)
		                    { return clippedUpdateRegion.intersects(pane.textRect); });
	const bool hasClippedDivider = !dividerRect.isEmpty() && clippedUpdateRegion.intersects(dividerRect);
	if (!hasClippedPane && !hasClippedDivider)
		return;

	QColor defaultTextColour = m_outputTextColour;
	if (!defaultTextColour.isValid())
		defaultTextColour =
		    m_output ? m_output->palette().color(QPalette::Text) : palette().color(QPalette::Text);
	const bool wrapEnabled     = m_output->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int  wrapWidthPixels = nativeWrapWidthPixels(panes.constFirst().textRect.width(), wrapEnabled);
	const int  localWrapWidthPixels =
	    nativeLocalWrapWidthPixels(panes.constFirst().textRect.width(), wrapEnabled);
	const int    lineSpacingSetting  = qMax(0, m_lineSpacing);
	const QFont &layoutFont          = m_output->font();
	const qreal  fallbackLineAdvance = nativeRowAdvance(layoutFont, lineSpacingSetting).pixels();
	if (!nativeLayoutCacheReadyFor(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
	                               layoutFont))
	{
		ensureNativeLayoutCaches(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
		                         layoutFont);
	}
	prepareNativePrimaryViewportAnchorLayout(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting,
	                                         layoutFont);
	syncNativeOutputScrollBarsFromLayout(lines, false);
	const qreal effectiveLineAdvance = m_nativeLayoutCachedRowAdvance.pixels() > 0.0
	                                       ? m_nativeLayoutCachedRowAdvance.pixels()
	                                       : fallbackLineAdvance;
	qreal       docY =
	    m_nativeLayoutHeightIndex.size() == lines.size() ? m_nativeLayoutHeightIndex.totalHeight() : 0.0;
	const int totalVisualRows =
	    effectiveLineAdvance > 0.0 ? qMax(0, static_cast<int>(std::round(docY / effectiveLineAdvance))) : 0;
	for (RenderPane &pane : panes)
	{
		if (!pane.view)
			continue;
		if (const QScrollBar *const bar = pane.view->verticalScrollBar())
		{
			pane.scrollY   = qMax(0, bar->value());
			pane.scrollMax = qMax(0, bar->maximum());
		}
	}

	int        nativeSelStartLine     = 0;
	int        nativeSelStartColumn   = 0;
	int        nativeSelEndLine       = 0;
	int        nativeSelEndColumn     = 0;
	const bool hasNativeSelection     = nativeOutputSelectionBounds(nativeSelStartLine, nativeSelStartColumn,
	                                                                nativeSelEndLine, nativeSelEndColumn);
	const int  selectionStartLineZero = nativeSelStartLine - 1;
	const int  selectionEndLineZero   = nativeSelEndLine - 1;
	const int  selectionStartColZero  = nativeSelStartColumn - 1;
	const int  selectionEndColZero    = nativeSelEndColumn - 1;
	constexpr QColor selectionColour(201, 180, 88, 64);
	const bool       fadeEnabled                = m_fadeEnabled && !m_frozen;
	const QDateTime  fadeNow                    = fadeEnabled ? QDateTime::currentDateTimeUtc() : QDateTime{};
	qint64           nextFadeUpdateMilliseconds = std::numeric_limits<qint64>::max();
	const auto       lineOpacity = [this, fadeEnabled, &fadeNow,
	                                &nextFadeUpdateMilliseconds](const QDateTime &timestamp) -> qreal
	{
		if (!fadeEnabled || !timestamp.isValid())
			return 1.0;

		qint64       ageMilliseconds          = qMax<qint64>(0, timestamp.msecsTo(fadeNow));
		const qint64 fadeAfterMilliseconds    = static_cast<qint64>(m_fadeOutputBufferAfterSeconds) * 1000;
		const qint64 fadeDurationMilliseconds = static_cast<qint64>(m_fadeOutputSeconds) * 1000;
		if (m_timeFadeCancelled.isValid())
		{
			const qint64 cancelledAge = m_timeFadeCancelled.msecsTo(fadeNow);
			if (cancelledAge >= 0 && cancelledAge < fadeAfterMilliseconds + fadeDurationMilliseconds &&
			    timestamp <= m_timeFadeCancelled)
			{
				ageMilliseconds = cancelledAge;
			}
		}

		if (ageMilliseconds <= fadeAfterMilliseconds)
		{
			nextFadeUpdateMilliseconds =
			    qMin(nextFadeUpdateMilliseconds, fadeAfterMilliseconds - ageMilliseconds + 1);
		}
		else if (ageMilliseconds < fadeAfterMilliseconds + fadeDurationMilliseconds)
		{
			nextFadeUpdateMilliseconds =
			    qMin(nextFadeUpdateMilliseconds,
				     qMin<qint64>(1000, fadeAfterMilliseconds + fadeDurationMilliseconds - ageMilliseconds));
		}
		return qBound(0.0, lineOpacityForTimestamp(timestamp, fadeNow), 1.0);
	};

	for (const RenderPane &pane : panes)
	{
		const QRegion clippedPaneRegion = clippedUpdateRegion.intersected(pane.textRect);
		const QRect   clippedPaneRect   = clippedPaneRegion.boundingRect();
		if (clippedPaneRect.isEmpty())
			continue;
		int   nativeMaxScroll  = qMax(0, static_cast<int>(std::ceil(docY)) - pane.textRect.height());
		int   effectiveScrollY = nativeMaxScroll > 0 ? qBound(0, pane.scrollY, nativeMaxScroll) : 0;

		qreal visibleTop    = static_cast<qreal>(effectiveScrollY) +
		                      static_cast<qreal>(clippedPaneRect.top() - pane.textRect.top());
		qreal visibleBottom = static_cast<qreal>(effectiveScrollY) +
		                      static_cast<qreal>(clippedPaneRect.bottom() - pane.textRect.top());

		painter->save();
		painter->setClipRegion(clippedPaneRegion);
		const bool drawSelectionForPane =
		    hasNativeSelection && pane.view == m_nativeOutputSelection.sourceView;
		int firstVisibleLine = nativeLayoutLineAtY(visibleTop);
		int lastVisibleLine  = qMin(sizeToInt(lines.size()) - 1, nativeLayoutLineAtY(visibleBottom));
		if (firstVisibleLine > lastVisibleLine)
		{
			painter->restore();
			updateNativeOutputPanePaintState(pane.view, pane.textRect, clippedPaneRegion, effectiveScrollY,
			                                 nativeMaxScroll, lines);
			continue;
		}
		if (ensureNativeLayoutRange(lines, qMax(0, firstVisibleLine - 2),
		                            qMin(sizeToInt(lines.size()) - 1, lastVisibleLine + 2), wrapWidthPixels,
		                            localWrapWidthPixels, lineSpacingSetting, layoutFont))
		{
			docY = m_nativeLayoutHeightIndex.size() == lines.size() ? m_nativeLayoutHeightIndex.totalHeight()
			                                                        : 0.0;
			nativeMaxScroll  = qMax(0, static_cast<int>(std::ceil(docY)) - pane.textRect.height());
			effectiveScrollY = nativeMaxScroll > 0 ? qBound(0, pane.scrollY, nativeMaxScroll) : 0;
			visibleTop       = static_cast<qreal>(effectiveScrollY) +
			                   static_cast<qreal>(clippedPaneRect.top() - pane.textRect.top());
			visibleBottom    = static_cast<qreal>(effectiveScrollY) +
			                   static_cast<qreal>(clippedPaneRect.bottom() - pane.textRect.top());
			firstVisibleLine = nativeLayoutLineAtY(visibleTop);
			lastVisibleLine  = qMin(sizeToInt(lines.size()) - 1, nativeLayoutLineAtY(visibleBottom));
		}
		qint64 rowCursor = m_nativeLayoutHeightIndex.rowPrefixAt(firstVisibleLine);
		qreal  lineTop   = m_nativeLayoutHeightIndex.rowAdvance().yForRows(rowCursor);
		for (int i = firstVisibleLine; i <= lastVisibleLine; ++i)
		{
			const NativeOutputRenderLine &line         = lines.at(i);
			const qint64                  lineFirstRow = rowCursor;
			rowCursor += m_nativeLayoutHeightIndex.rowCountAt(i);
			const qreal lineBottom = m_nativeLayoutHeightIndex.rowAdvance().yForRows(rowCursor);
			const int   lineY      = static_cast<int>(
			    std::floor(static_cast<qreal>(pane.textRect.top() - effectiveScrollY) + lineTop));
			const int lineBottomY = static_cast<int>(
			    std::ceil(static_cast<qreal>(pane.textRect.top() - effectiveScrollY) + lineBottom));
			QRect lineBackgroundRect(pane.textRect.left(), lineY, pane.textRect.width(),
			                         qMax(1, lineBottomY - lineY));
			lineBackgroundRect = lineBackgroundRect.intersected(clippedPaneRect);
			if (lineBackgroundRect.isEmpty() || !clippedPaneRegion.intersects(lineBackgroundRect))
			{
				lineTop = lineBottom;
				continue;
			}
			const qreal opacity = lineOpacity(line.fadeTimestamp);
			if ((line.flags & WorldRuntime::LineHorizontalRule) != 0)
			{
				const int leftX  = pane.textRect.left() + 10;
				const int rightX = pane.textRect.right() - 10;
				if (leftX <= rightX)
				{
					const qreal lineHeight = qMax<qreal>(1.0, lineBottom - lineTop);
					const int   baseY      = static_cast<int>(
					    std::round(pane.textRect.top() - effectiveScrollY + lineTop + (lineHeight / 2.0)));
					painter->save();
					if (opacity < 0.999)
						painter->setOpacity(painter->opacity() * opacity);
					painter->setPen(QColor(132, 132, 132));
					painter->drawLine(leftX, baseY, rightX, baseY);
					painter->setPen(QColor(198, 198, 198));
					painter->drawLine(leftX, baseY + 1, rightX, baseY + 1);
					painter->restore();
				}
			}

			if (line.text.isEmpty())
			{
				lineTop = lineBottom;
				continue;
			}

			const QTextLayout *layout = nativeLayoutForLine(i);
			if (!layout || layout->lineCount() <= 0)
			{
				lineTop = lineBottom;
				continue;
			}

			QVector<QRectF> selectionRects;
			if (drawSelectionForPane && i >= selectionStartLineZero && i <= selectionEndLineZero)
			{
				const int textSize = sizeToInt(line.text.size());
				const int lineStart =
				    (i == selectionStartLineZero) ? qBound(0, selectionStartColZero, textSize) : 0;
				const int lineEnd =
				    (i == selectionEndLineZero) ? qBound(0, selectionEndColZero, textSize) : textSize;
				if (lineEnd > lineStart)
				{
					for (int row = 0; row < layout->lineCount(); ++row)
					{
						const QTextLine textLine = layout->lineAt(row);
						if (!textLine.isValid())
							continue;
						const int rowStart     = textLine.textStart();
						const int rowEnd       = rowStart + textLine.textLength();
						const int overlapStart = qMax(lineStart, rowStart);
						const int overlapEnd   = qMin(lineEnd, rowEnd);
						if (overlapEnd <= overlapStart)
							continue;

						qreal x1 = textLine.cursorToX(overlapStart);
						qreal x2 = textLine.cursorToX(overlapEnd);
						if (x2 < x1)
							qSwap(x1, x2);
						const qreal rowY =
						    static_cast<qreal>(pane.textRect.top() - effectiveScrollY) +
						    m_nativeLayoutHeightIndex.rowAdvance().yForRows(lineFirstRow + row);
						selectionRects.push_back(QRectF(
						    static_cast<qreal>(pane.textRect.left()) + x1, rowY, qMax<qreal>(1.0, x2 - x1),
						    m_nativeLayoutHeightIndex.rowAdvance().yForRows(lineFirstRow + row + 1) -
						        m_nativeLayoutHeightIndex.rowAdvance().yForRows(lineFirstRow + row)));
					}
				}
			}

			const QPointF layoutPosition(static_cast<qreal>(pane.textRect.left()),
			                             static_cast<qreal>(pane.textRect.top() - effectiveScrollY) +
			                                 lineTop);
			painter->save();
			if (opacity < 0.999)
				painter->setOpacity(painter->opacity() * opacity);
			QColor fallbackColour = defaultTextColour;
			if (!fallbackColour.isValid())
				fallbackColour = m_output->palette().color(QPalette::Text);
			painter->setFont(layoutFont);
			painter->setPen(fallbackColour);
			layout->draw(painter, layoutPosition);
			painter->restore();

			for (const QRectF &rect : std::as_const(selectionRects))
				painter->fillRect(rect, selectionColour);
			lineTop = lineBottom;
		}
		painter->restore();
		updateNativeOutputPanePaintState(pane.view, pane.textRect, clippedPaneRegion, effectiveScrollY,
		                                 nativeMaxScroll, lines);
	}
	if (fadeEnabled && nextFadeUpdateMilliseconds != std::numeric_limits<qint64>::max())
	{
		ensureFadeTimer()->start(static_cast<int>(qBound(
		    qint64{1}, nextFadeUpdateMilliseconds, static_cast<qint64>(std::numeric_limits<int>::max()))));
	}
	else if (m_fadeTimer)
	{
		m_fadeTimer->stop();
	}
	if (!dividerRect.isEmpty())
	{
		const QRegion clippedDividerRegion = clippedUpdateRegion.intersected(dividerRect);
		if (!clippedDividerRegion.isEmpty())
		{
			QColor markerColor = m_input ? m_input->palette().color(QPalette::Mid) : QColor();
			if (!markerColor.isValid() && m_input)
				markerColor = m_input->palette().color(QPalette::Dark);
			if (!markerColor.isValid())
				markerColor = QColor(132, 132, 132);
			markerColor = markerColor.lighter(165);
			if (m_outputBackground.isValid())
			{
				const int bgLum     = qGray(m_outputBackground.rgb());
				int       markerLum = qGray(markerColor.rgb());
				if (qAbs(markerLum - bgLum) < 52)
				{
					if (bgLum < 128)
						markerColor = markerColor.lighter(145);
					else
						markerColor = markerColor.darker(145);
					markerLum = qGray(markerColor.rgb());
					if (qAbs(markerLum - bgLum) < 52)
						markerColor = (bgLum < 128) ? QColor(190, 190, 190) : QColor(64, 64, 64);
				}
			}
			painter->save();
			painter->setClipRegion(clippedDividerRegion);
			painter->fillRect(dividerRect, markerColor);
			painter->restore();
		}
	}
	if (diagnosticsEnabled)
	{
		m_nativeOutputCanvas->setProperty("qmud_native_visual_row_count", totalVisualRows);
		m_nativeOutputCanvas->setProperty("qmud_native_layout_cache_resets", m_nativeLayoutCacheResets);
		m_nativeOutputCanvas->setProperty("qmud_native_layout_row_measurements",
		                                  m_nativeLayoutRowMeasurements);
	}
}

void WorldView::handleOutputWheel(const QWheelEvent *event)
{
	if (!m_outputScrollBar || !event)
		return;

	const QPoint angleDelta    = event->angleDelta();
	const QPoint pixelDelta    = event->pixelDelta();
	const bool   preferAngle   = !angleDelta.isNull();
	const int    wheelLineStep = m_globalViewSettings->smootherScrolling ? 1 : 5;
	const int    lineUnits     = outputScrollUnitsPerLine();

	int          scrollDelta = 0;
	if (preferAngle)
	{
		const int delta = angleDelta.y();
		if (delta == 0)
			return;

		if (m_wheelAngleRemainderY != 0 &&
		    ((m_wheelAngleRemainderY > 0 && delta < 0) || (m_wheelAngleRemainderY < 0 && delta > 0)))
		{
			// Suppress tiny opposite-direction deltas from sensitive wheels unless they
			// are large enough to clearly indicate a real direction change.
			const int reversalGuard = qMax(60, 120 - qAbs(m_wheelAngleRemainderY));
			if (qAbs(delta) < reversalGuard)
				return;
			m_wheelAngleRemainderY = 0;
		}

		// Prefer notch-based wheel deltas when available.
		// This avoids high-resolution pixel deltas making wheel scroll feel one-line-at-a-time.
		m_wheelAngleRemainderY += delta;
		const int steps = m_wheelAngleRemainderY / 120;
		m_wheelAngleRemainderY %= 120;
		if (steps != 0)
			scrollDelta = steps * wheelLineStep * lineUnits;
	}
	else if (!pixelDelta.isNull())
	{
		const int delta = pixelDelta.y();
		if (delta == 0)
			return;

		m_wheelAngleRemainderY = 0;
		scrollDelta            = delta;
	}
	if (scrollDelta == 0)
		return;
	static_cast<void>(synchronizePendingOutputScrollPosition());
	QScrollBar *const bar = m_output ? m_output->verticalScrollBar() : nullptr;
	setSemanticOutputScrollPosition(bar, m_outputScrollBar->value() - scrollDelta);
	noteUserScrollAction();
}

void WorldView::setScrollbackSplitActive(bool active)
{
	if (!m_commandInteractionEnabled)
		active = false;
	if (m_scrollbackSplitActive == active)
		return;
	if (!active)
		persistScrollbackSplitRatio();
	clearNativePrimaryViewportAnchor();
	m_scrollbackSplitActive = active;
	if (!m_outputSplitter || !m_liveOutput)
		return;
	m_outputSplitter->setHandleWidth(m_scrollbackSplitActive ? m_splitViewDividerWidth : 0);

	if (m_scrollbackSplitActive)
	{
		m_nativeSplitTopHeadTrimAdjustedRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		applyScrollbackSplitRatio();
		if (!m_frozen)
			scrollViewToEnd(m_liveOutput);
	}
	else
	{
		clearAccessibleOutputReviewCursor();
		m_outputSplitter->setSizes(QList<int>() << 1 << 0);
		if (m_lastOutputSelectionView == m_liveOutput)
			m_lastOutputSelectionView = m_output;
		if (m_nativeOutputSelection.sourceView == m_liveOutput)
		{
			const NativeOutputSelectionState previousSelection = m_nativeOutputSelection;
			const QRect oldRepaintRect         = nativeOutputSelectionRepaintRect(previousSelection);
			m_nativeOutputSelection.sourceView = m_output;
			QRect repaintRect                  = oldRepaintRect;
			appendValidRepaintRect(repaintRect, nativeOutputSelectionRepaintRect(m_nativeOutputSelection));
			if (repaintRect.isValid())
				requestNativeOutputRepaint(repaintRect);
		}
		m_userScrollAction = false;
		if (!m_frozen && m_commandInteractionEnabled)
			scrollViewToEnd(m_output);
	}
	syncNativeOutputScrollBarsFromLayout(nativeOutputRenderLines());
	requestNativeOutputRepaint();
	notifySemanticOutputViewportChanged(true);
}

void WorldView::clearPendingNativeRuntimeStructuralEdits() const
{
	m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive = -1;
	m_nativeRenderModel->m_nativeRuntimeAppendPending                  = false;
	m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex             = -1;
	m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive     = -1;
	m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending        = 0;
}

void WorldView::transformPendingNativeRuntimeRestitches(
    const std::span<const WorldRuntime::OutputBufferEdit> structuralEdits) const
{
	if (structuralEdits.empty())
		return;

	if (m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex >= 0)
	{
		if (m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive <
		        m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex ||
		    !WorldRuntime::transformOutputBufferRange(
		        m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex,
		        m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive, structuralEdits))
		{
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex        = 0;
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive = -1;
		}
	}
	else if (m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex >= 0)
	{
		int transformedFirst = m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex;
		int transformedLast  = transformedFirst + 1;
		if (!WorldRuntime::transformOutputBufferRange(transformedFirst, transformedLast, structuralEdits))
		{
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex        = 0;
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive = -1;
			m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex              = -1;
		}
		else if (transformedFirst == transformedLast)
		{
			m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex = -1;
		}
		else if (transformedLast == transformedFirst + 1)
		{
			m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex = transformedFirst;
		}
		else
		{
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex        = transformedFirst;
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive = transformedLast;
			m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex              = -1;
		}
	}

	if (m_nativeRenderModel->m_nativeRuntimeAppendPending &&
	    m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex >= 0)
	{
		if (m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive <
		        m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex ||
		    !WorldRuntime::transformOutputBufferRange(
		        m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex,
		        m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive, structuralEdits))
		{
			m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex         = 0;
			m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive = -1;
		}
		else if (m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex ==
		         m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive)
		{
			m_nativeRenderModel->m_nativeRuntimeAppendPending              = false;
			m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex         = -1;
			m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive = -1;
		}
	}
}

void WorldView::applyScrollbackSplitRatio()
{
	if (!m_outputSplitter || !m_scrollbackSplitActive)
		return;
	const int            ratio = qBound(QMudSplitView::kMinimumLivePaneRatio, m_splitViewLivePaneRatio,
	                                    QMudSplitView::kMaximumLivePaneRatio);
	QScopedValueRollback applyingRatio(m_applyingScrollbackSplitRatio, true);
	m_outputSplitter->setSizes(QList<int>() << QMudSplitView::kRatioScale - ratio << ratio);
}

void WorldView::captureScrollbackSplitRatio()
{
	if (!m_outputSplitter || !m_scrollbackSplitActive)
		return;
	const QList<int> sizes = m_outputSplitter->sizes();
	if (sizes.size() < 2 || sizes.at(0) <= 0 || sizes.at(1) < 0)
		return;
	const qint64 total      = static_cast<qint64>(sizes.at(0)) + sizes.at(1);
	const qint64 scaledLive = static_cast<qint64>(sizes.at(1)) * QMudSplitView::kRatioScale;
	m_splitViewLivePaneRatio =
	    qBound(QMudSplitView::kMinimumLivePaneRatio, static_cast<int>((scaledLive + total / 2) / total),
		       QMudSplitView::kMaximumLivePaneRatio);
	m_splitViewLivePaneRatioDirty = true;
}

void WorldView::persistScrollbackSplitRatio()
{
	if (!m_splitViewLivePaneRatioDirty || !m_runtime || m_runtime->view() != this)
		return;

	const WorldNumericOption *const option = QMudWorldOptions::findWorldNumericOption(
	    QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName));
	if (!option)
		return;
	const auto currentValue = QMudWorldOptions::publicNumericOptionValue(
	    *option, m_runtime->worldAttributes().value(QString::fromLatin1(option->name)));
	if (currentValue && *currentValue == m_splitViewLivePaneRatio)
	{
		m_splitViewLivePaneRatioDirty = false;
		return;
	}
	if (m_runtime->setOptionItem(*option, m_splitViewLivePaneRatio) == eOK)
		m_splitViewLivePaneRatioDirty = false;
}

void WorldView::markNativeRuntimeRangeRestitchPending(
    const int runtimeLineIndex, const int runtimeLineEndExclusive,
    const std::span<const WorldRuntime::OutputBufferEdit> structuralEdits, const int removedHeadCount) const
{
	if (!m_runtime || runtimeLineIndex < 0)
		return;

	m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::RuntimeLive;
	transformPendingNativeRuntimeRestitches(structuralEdits);
	int firstChangedIndex = runtimeLineIndex;
	int lastChangedIndexExclusive =
	    runtimeLineEndExclusive >= runtimeLineIndex ? runtimeLineEndExclusive : -1;
	if (m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex < 0)
	{
		if (m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex >= 0)
		{
			firstChangedIndex =
			    qMin(firstChangedIndex, m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex);
			if (lastChangedIndexExclusive >= 0)
				lastChangedIndexExclusive = qMax(lastChangedIndexExclusive,
				                                 m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex + 1);
			m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex = -1;
		}
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex        = firstChangedIndex;
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive = lastChangedIndexExclusive;
	}
	else
	{
		m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex =
		    qMin(m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex, firstChangedIndex);
		if (m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive < 0 ||
		    lastChangedIndexExclusive < 0)
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive = -1;
		else
			m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive =
			    qMax(m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive,
				     lastChangedIndexExclusive);
	}
	m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending = static_cast<int>(
	    qMin<qint64>(std::numeric_limits<int>::max(),
		             static_cast<qint64>(m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending) +
		                 qMax(0, removedHeadCount)));
}

const WorldView::NativeOutputRenderLines &
WorldView::synchronizeNativeRuntimeOutputPresentation(const bool allowLayoutBuild, const bool followTail)
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (m_nativeConsumedRenderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
		consumeNativeRenderCacheDelta(m_nativeRenderModel->m_nativeRenderCacheDelta);
	QRegion panes(nativeOutputPaneRect(m_output));
	if (m_scrollbackSplitActive && m_liveOutput && m_liveOutput->isVisible())
		panes += nativeOutputPaneRect(m_liveOutput);
	const bool textOccluded = m_nativeOutputPaintPlan.valid && !panes.isEmpty() &&
	                          panes.intersected(m_nativeOutputPaintPlan.baseVisible).isEmpty();
	syncNativeOutputScrollBarsFromLayout(lines,
	                                     allowLayoutBuild || !m_outputPresentationExposed || textOccluded);
	if (followTail && !m_frozen && m_commandInteractionEnabled)
	{
		if (m_scrollbackSplitActive)
			scrollViewToEnd(m_liveOutput);
		else
			scrollViewToEnd(m_output);
	}
	applyPendingNativeSelectionRenderDelta(lines);
	clearNativeSelectionIfSourceViewportMissing(m_output);
	clearNativeSelectionIfSourceViewportMissing(m_liveOutput);
	notifyAccessibleOutputPresented(lines);
	return lines;
}

void WorldView::requestNativeRuntimeOutputPresentationSync(const bool allowLayoutBuild, const bool followTail)
{
	if (m_runtime)
		m_runtime->recordIncomingPresentationRequests(true, false, false);
	queueSemanticOutputRepaint(followTail ? SemanticOutputRepaint::PresentationVisible
	                                      : SemanticOutputRepaint::PresentationDelta);
	m_nativeRuntimeOutputPresentationNeedsLayoutSync =
	    m_nativeRuntimeOutputPresentationNeedsLayoutSync || allowLayoutBuild || !m_outputPresentationExposed;
	m_nativeRuntimeOutputPresentationFollowTail = m_nativeRuntimeOutputPresentationFollowTail || followTail;
	scheduleNativeRuntimeOutputPresentationSync(true);
	requestDrawOutputWindowNotification();
}

void WorldView::scheduleNativeRuntimeOutputPresentationSync(const bool releaseOutputRequests)
{
	if (releaseOutputRequests && m_runtimeOutputMutationBatchDepth > 0 &&
	    (!m_runtime || m_presentedIncomingReadyRevision == m_eligibleIncomingOutputRevision ||
	     m_runtime->m_incomingStreamPresentationBatchDepth == 0 ||
	     m_runtime->m_outputViewMutationBatchDepth != m_runtime->m_incomingStreamPresentationBatchDepth))
	{
		m_nativeRuntimeOutputPresentationDeferredUntilBatchEnd = true;
		return;
	}
	if (releaseOutputRequests)
	{
		m_readyOutputPresentationPending = true;
		m_readyOutputPresentationNeedsLayout |= m_nativeRuntimeOutputPresentationNeedsLayoutSync;
		m_readyOutputPresentationFollowTail |= m_nativeRuntimeOutputPresentationFollowTail;
		if (m_runtimeOutputMutationBatchDepth == 0)
		{
			m_nativeRuntimeOutputPresentationNeedsLayoutSync       = false;
			m_nativeRuntimeOutputPresentationFollowTail            = false;
			m_nativeRuntimeOutputPresentationDeferredUntilBatchEnd = false;
		}
	}
	if (m_nativeRuntimeOutputPresentationQueued)
		return;

	m_nativeRuntimeOutputPresentationQueued = true;
	const quint64       bindingGeneration   = m_nativeOutputPresentationBindingGeneration;
	QPointer<WorldView> that(this);
	const bool          queued = QMetaObject::invokeMethod(
	    this,
	    [that, bindingGeneration]
	    {
		    if (!that || bindingGeneration != that->m_nativeOutputPresentationBindingGeneration)
			    return;
		    if (!that->m_nativeRuntimeOutputPresentationQueued)
			    return;
		    QScopedValueRollback presenting(that->m_presentingCompletedOutput, true);
		    const quint64        outputRevision = that->m_eligibleIncomingOutputRevision;
		    const bool           releaseOutput = std::exchange(that->m_readyOutputPresentationPending, false);
		    const bool miniWindowsReady = std::exchange(that->m_readyIncomingMiniWindowPresentation, false);
		    const bool allowLayoutBuild = that->m_readyOutputPresentationNeedsLayout;
		    const bool followTail       = that->m_readyOutputPresentationFollowTail;
		    that->m_nativeRuntimeOutputPresentationQueued = false;
		    that->m_readyOutputPresentationNeedsLayout    = false;
		    that->m_readyOutputPresentationFollowTail     = false;
		    if (releaseOutput)
			    static_cast<void>(
			        that->synchronizeNativeRuntimeOutputPresentation(allowLayoutBuild, followTail));
#ifndef NDEBUG
		    if (that->m_nativeRangeRestitchDiagCount > 0)
		    {
			    qInfo().nospace() << "[QMud][RangeRestitch] count=" << that->m_nativeRangeRestitchDiagCount
			                      << " minStart=" << that->m_nativeRangeRestitchDiagMinStart
			                      << " rebuiltTotal=" << that->m_nativeRangeRestitchDiagRebuiltTotal
			                      << " rebuiltMax=" << that->m_nativeRangeRestitchDiagRebuiltMax
			                      << " droppedTotal=" << that->m_nativeRangeRestitchDiagDroppedTotal
			                      << " droppedMax=" << that->m_nativeRangeRestitchDiagDroppedMax;
			    that->m_nativeRangeRestitchDiagCount        = 0;
			    that->m_nativeRangeRestitchDiagMinStart     = -1;
			    that->m_nativeRangeRestitchDiagRebuiltTotal = 0;
			    that->m_nativeRangeRestitchDiagRebuiltMax   = 0;
			    that->m_nativeRangeRestitchDiagDroppedTotal = 0;
			    that->m_nativeRangeRestitchDiagDroppedMax   = 0;
		    }
		    that->logAndResetNativeAppendDiagnostics();
#endif
		    that->finalizeNativeOutputPresentationUpdate(outputRevision, miniWindowsReady);
	    },
	    Qt::QueuedConnection);
	if (!queued)
	{
		QScopedValueRollback presenting(m_presentingCompletedOutput, true);
		const quint64        outputRevision     = m_eligibleIncomingOutputRevision;
		const bool           releaseOutput      = std::exchange(m_readyOutputPresentationPending, false);
		const bool           miniWindowsReady   = std::exchange(m_readyIncomingMiniWindowPresentation, false);
		const bool           allowLayoutBuild   = m_readyOutputPresentationNeedsLayout;
		const bool           followTail         = m_readyOutputPresentationFollowTail;
		m_nativeRuntimeOutputPresentationQueued = false;
		m_readyOutputPresentationNeedsLayout    = false;
		m_readyOutputPresentationFollowTail     = false;
		if (releaseOutput)
			static_cast<void>(synchronizeNativeRuntimeOutputPresentation(allowLayoutBuild, followTail));
#ifndef NDEBUG
		if (m_nativeRangeRestitchDiagCount > 0)
		{
			qInfo().nospace() << "[QMud][RangeRestitch] count=" << m_nativeRangeRestitchDiagCount
			                  << " minStart=" << m_nativeRangeRestitchDiagMinStart
			                  << " rebuiltTotal=" << m_nativeRangeRestitchDiagRebuiltTotal
			                  << " rebuiltMax=" << m_nativeRangeRestitchDiagRebuiltMax
			                  << " droppedTotal=" << m_nativeRangeRestitchDiagDroppedTotal
			                  << " droppedMax=" << m_nativeRangeRestitchDiagDroppedMax;
			m_nativeRangeRestitchDiagCount        = 0;
			m_nativeRangeRestitchDiagMinStart     = -1;
			m_nativeRangeRestitchDiagRebuiltTotal = 0;
			m_nativeRangeRestitchDiagRebuiltMax   = 0;
			m_nativeRangeRestitchDiagDroppedTotal = 0;
			m_nativeRangeRestitchDiagDroppedMax   = 0;
		}
		logAndResetNativeAppendDiagnostics();
#endif
		finalizeNativeOutputPresentationUpdate(outputRevision, miniWindowsReady);
		return;
	}
}

bool WorldView::hasPendingOutputPresentationWork() const
{
	const bool incomingDrawDeferred = !m_forceOutputPresentation && m_runtime &&
	                                  !m_runtime->m_incomingPresentationChunks.isEmpty() &&
	                                  m_eligibleIncomingDrawRevision == m_presentedIncomingDrawRevision;
	return incomingDrawDeferred || m_runtimeOutputMutationBatchDepth > 0 ||
	       m_nativeRuntimeOutputPresentationQueued ||
	       m_nativeRuntimeOutputPresentationDeferredUntilBatchEnd || m_runtimeBatchPartialClearPending;
}

bool WorldView::runtimeOutputTailAdvanced() const
{
	if (!m_runtime || m_runtime->lines().isEmpty())
		return false;
	if (!m_nativeRenderModel->m_nativeRenderLineCacheValid ||
	    m_nativeRenderModel->m_nativeRenderLineCacheSource == NativeRenderCacheSource::Standalone)
		return true;
	return m_runtime->lines().constLast().lineNumber >
	       m_nativeRenderModel->m_nativeCachedRuntimeLastLineNumber;
}

void WorldView::prepareRuntimeOutputMutationPresentation(const bool tailAdvanced) const
{
	if (m_runtimeOutputMutationBatchDepth == 0)
		removeNativePartialRenderLineOverlay();
	m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::RuntimeLive;
	m_accessibleOutputPendingTailAppend                = tailAdvanced;
	syncOutputTextVisibilityForNativeCanvas();
}

void WorldView::finalizeNativeOutputPresentationUpdate(const quint64 outputRevision,
                                                       const bool    miniWindowsReady)
{
	const bool readyOutput = outputRevision != m_presentedIncomingReadyRevision;
	if (miniWindowsReady)
	{
		QScopedValueRollback forceGraphics(m_forceOutputPresentation, true);
		synchronizePendingMiniWindowPresentation();
		if (m_runtime && m_commandInteractionEnabled &&
		    m_runtime->m_pendingMiniWindowChangeEffects.testFlag(MiniWindowChangeEffect::Layout))
			updateWrapMargin();
		refreshMiniWindows();
	}
	QScopedValueRollback forcePresentation(m_forceOutputPresentation,
	                                       m_forceOutputPresentation || readyOutput);
	dispatchPendingDrawOutputWindowNotification();
	releaseSemanticOutputRepaint();
	m_presentedIncomingReadyRevision = qMax(m_presentedIncomingReadyRevision, outputRevision);
}

void WorldView::requestSemanticOutputRepaint(const SemanticOutputRepaint repaint,
                                             const bool                  preserveDuringCallbackSuppression)
{
	if (m_runtime && repaint != SemanticOutputRepaint::None)
		m_runtime->recordIncomingPresentationRequests(true, false, false);
	queueSemanticOutputRepaint(repaint);
	requestDrawOutputWindowNotification(preserveDuringCallbackSuppression);
	releaseSemanticOutputRepaint();
}

void WorldView::queueSemanticOutputRepaint(const SemanticOutputRepaint repaint)
{
	auto &pending = m_runtimeOutputMutationBatchDepth > 0 && !m_presentingCompletedOutput
	                    ? m_batchedSemanticOutputRepaint
	                    : m_pendingSemanticOutputRepaint;
	if (static_cast<int>(repaint) > static_cast<int>(pending))
		pending = repaint;
}

bool WorldView::nativeOutputEntryVisible(const WorldRuntime::LineEntry &entry, const int runtimeIndex) const
{
	if ((entry.flags & WorldRuntime::LineHidden) != 0)
		return false;
	if (m_incomingOutputCheckpoint && entry.incomingPresentationPending)
	{
		m_incomingCheckpointFirstExcludedIndex =
		    m_incomingCheckpointFirstExcludedIndex < 0
		        ? runtimeIndex
		        : qMin(m_incomingCheckpointFirstExcludedIndex, runtimeIndex);
		return false;
	}
	return true;
}

void WorldView::presentReadyIncomingChunk(const bool outputRequested, const bool miniWindowsRequested,
                                          const bool drawRequested)
{
	if (!m_runtime)
		return;
	const quint64 revision = m_runtime->m_incomingPresentationReadyRevision;
	if (outputRequested)
		m_eligibleIncomingOutputRevision = revision;
	if (outputRequested || drawRequested)
		m_eligibleIncomingDrawRevision = revision;
	m_readyIncomingMiniWindowPresentation |= miniWindowsRequested;
	if (outputRequested && m_runtime && m_runtimeOutputMutationBatchDepth > 0 &&
	    m_runtime->m_incomingStreamPresentationBatchDepth > 0 &&
	    m_runtime->m_outputViewMutationBatchDepth == m_runtime->m_incomingStreamPresentationBatchDepth)
	{
		QScopedValueRollback checkpoint(m_incomingOutputCheckpoint, true);
		m_incomingCheckpointFirstExcludedIndex = -1;
		if (m_runtimeOutputMutationBatchNeedsRebuild)
		{
			m_nativeRenderModel->m_nativeRenderLineCacheValid = false;
			m_runtimeOutputMutationBatchNeedsRebuild          = false;
		}
		static_cast<void>(nativeOutputRenderLines(true));
		if (m_incomingCheckpointFirstExcludedIndex >= 0)
			markNativeRuntimeRangeRestitchPending(m_incomingCheckpointFirstExcludedIndex, -1, {}, 0);
	}
	// A ready checkpoint may use batched requirements, but the active line still owns its copy.
	if (outputRequested && m_runtimeOutputMutationBatchDepth > 0 &&
	    static_cast<int>(m_batchedSemanticOutputRepaint) > static_cast<int>(m_pendingSemanticOutputRepaint))
		m_pendingSemanticOutputRepaint = m_batchedSemanticOutputRepaint;
	const bool barrierEmpty  = m_runtime->m_incomingPresentationChunks.isEmpty();
	const bool pendingOutput = m_pendingSemanticOutputRepaint != SemanticOutputRepaint::None ||
	                           m_nativeRuntimeOutputPresentationDeferredUntilBatchEnd ||
	                           m_nativeRuntimeOutputPresentationNeedsLayoutSync ||
	                           m_nativeRuntimeOutputPresentationFollowTail;
	const bool releaseOutput = pendingOutput && (outputRequested || barrierEmpty);
	if (releaseOutput || m_readyIncomingMiniWindowPresentation)
		scheduleNativeRuntimeOutputPresentationSync(releaseOutput);
	else
	{
		if (outputRequested && !m_nativeRuntimeOutputPresentationQueued)
			m_presentedIncomingReadyRevision = qMax(m_presentedIncomingReadyRevision, revision);
		replayPendingDrawOutputWindowNotification();
	}
}

bool WorldView::shouldDeferIncomingPresentation() const
{
	return !m_forceOutputPresentation && m_runtime && !m_runtime->m_incomingPresentationChunks.isEmpty() &&
	       m_presentedIncomingReadyRevision == m_eligibleIncomingOutputRevision;
}

void WorldView::releaseSemanticOutputRepaint()
{
	if (shouldDeferIncomingPresentation())
		return;
	if (m_pendingSemanticOutputRepaint == SemanticOutputRepaint::None)
		return;
	if (m_nativeRuntimeOutputPresentationQueued)
		return;
	if (!m_outputPresentationExposed)
	{
		m_outputPresentationRepaintDeferred = true;
		clearNativeOutputScrollBlitState();
		return;
	}

	const SemanticOutputRepaint repaint = m_pendingSemanticOutputRepaint;
	m_pendingSemanticOutputRepaint      = SemanticOutputRepaint::None;

	switch (repaint)
	{
	case SemanticOutputRepaint::Tail:
		requestNativeOutputTailRepaint();
		break;
	case SemanticOutputRepaint::PresentationDelta:
		requestNativeOutputPresentationRepaint(false);
		break;
	case SemanticOutputRepaint::PresentationVisible:
		requestNativeOutputPresentationRepaint(true);
		break;
	case SemanticOutputRepaint::Full:
		requestNativeOutputRepaint();
		break;
	case SemanticOutputRepaint::None:
		break;
	}
}

void WorldView::resetNativeOutputPresentationRequestState()
{
	m_presentedIncomingReadyRevision      = 0;
	m_eligibleIncomingOutputRevision      = 0;
	m_eligibleIncomingDrawRevision        = 0;
	m_presentedIncomingDrawRevision       = 0;
	m_readyOutputPresentationPending      = false;
	m_readyIncomingMiniWindowPresentation = false;
	m_nativeOutputPaintPlan               = {};
	m_nativeMiniWindowCoverage.clear();
	m_nativeForegroundImageCoverage = {};
	m_nativeBackgroundImageCoverage = {};
	clearNativeOutputScrollBlitState();
	++m_nativeOutputPresentationBindingGeneration;
	m_nativeRuntimeOutputPresentationQueued                = false;
	m_nativeRuntimeOutputPresentationNeedsLayoutSync       = false;
	m_nativeRuntimeOutputPresentationFollowTail            = false;
	m_nativeRuntimeOutputPresentationDeferredUntilBatchEnd = false;
	m_readyOutputPresentationNeedsLayout                   = false;
	m_readyOutputPresentationFollowTail                    = false;
	m_batchedSemanticOutputRepaint                         = SemanticOutputRepaint::None;
	clearNativePrimaryViewportAnchor();
	replayPendingDrawOutputWindowNotification();
	releaseSemanticOutputRepaint();
}

void WorldView::scrollViewToEnd(const WrapTextBrowser *view)
{
	if (!view)
		return;
	QScrollBar *const bar = view->verticalScrollBar();
	if (!bar)
		return;
	NativeOutputScrollState *const state = nativeOutputScrollStateForView(view);
	if (!m_outputPresentationExposed && state && state->valid)
	{
		const bool changed = state->value != state->maximum;
		state->value       = state->maximum;
		if (changed && view == m_output)
			emit outputScrollChanged();
		return;
	}
	bar->setValue(bar->maximum());
}

WrapTextBrowser *WorldView::activeOutputView() const
{
	if (m_scrollbackSplitActive && m_liveOutput)
		return m_liveOutput;
	return m_output;
}

void WorldView::scrollOutputToStart()
{
	if (!m_output)
		return;
	static_cast<void>(synchronizePendingOutputScrollPosition());
	if (QScrollBar *bar = m_output->verticalScrollBar())
	{
		const NativeOutputScrollState state   = nativeOutputScrollState(m_output);
		const bool                    changed = setSemanticOutputScrollPosition(bar, state.minimum);
		syncOutputScrollbackReviewState(true, changed);
	}
	else
		syncOutputScrollbackReviewState();
	requestNativeOutputRepaint();
}

void WorldView::scrollOutputToEnd()
{
	static_cast<void>(synchronizePendingOutputScrollPosition());
	if (m_scrollbackSplitActive)
	{
		collapseScrollbackSplitToLiveOutput();
		requestNativeOutputRepaint();
		return;
	}
	if (m_output)
	{
		if (QScrollBar *const bar = m_output->verticalScrollBar())
			setSemanticOutputScrollPosition(bar, nativeOutputScrollState(m_output).maximum);
		clearAccessibleOutputReviewCursor();
	}
	requestNativeOutputRepaint();
}

void WorldView::scrollOutputPageUp()
{
	if (!m_output)
		return;
	static_cast<void>(synchronizePendingOutputScrollPosition());
	if (QScrollBar *bar = m_output->verticalScrollBar())
	{
		const NativeOutputScrollState state = nativeOutputScrollState(m_output);
		const bool changed = setSemanticOutputScrollPosition(bar, state.value - state.pageStep);
		syncOutputScrollbackReviewState(true, changed);
	}
	else
		syncOutputScrollbackReviewState();
	requestNativeOutputRepaint();
}

void WorldView::scrollOutputPageDown()
{
	if (!m_output)
		return;
	static_cast<void>(synchronizePendingOutputScrollPosition());
	if (QScrollBar *bar = m_output->verticalScrollBar())
	{
		const NativeOutputScrollState state = nativeOutputScrollState(m_output);
		const bool changed = setSemanticOutputScrollPosition(bar, state.value + state.pageStep);
		syncOutputScrollbackReviewState(true, changed);
	}
	else
		syncOutputScrollbackReviewState();
	requestNativeOutputRepaint();
}

void WorldView::scrollOutputLineUp()
{
	if (!m_output)
		return;
	static_cast<void>(synchronizePendingOutputScrollPosition());
	scrollOutputLines(-1);
}

void WorldView::scrollOutputLineDown()
{
	if (!m_output)
		return;
	static_cast<void>(synchronizePendingOutputScrollPosition());
	scrollOutputLines(1);
}

void WorldView::scrollOutputLines(const int lineCount)
{
	if (!m_output || lineCount == 0)
		return;
	if (QScrollBar *bar = m_output->verticalScrollBar())
	{
		const NativeOutputScrollState state = nativeOutputScrollState(m_output);
		const qint64                  target =
		    static_cast<qint64>(state.value) + static_cast<qint64>(lineCount) * outputScrollUnitsPerLine();
		const bool changed = setSemanticOutputScrollPosition(
		    bar, static_cast<int>(std::clamp<qint64>(target, state.minimum, state.maximum)));
		syncOutputScrollbackReviewState(true, changed);
	}
	else
		syncOutputScrollbackReviewState();
	requestNativeOutputRepaint();
}

void WorldView::updateNativeOutputSelectionAutoScroll(const QPoint &globalPos) const
{
	if (!m_nativeOutputSelection.dragging || m_nativeOutputSelection.sourceView != m_output ||
	    !nativeOutputInteractionActive() || !m_outputPresentationExposed || !m_output ||
	    !m_output->viewport() || m_output->viewport()->rect().isEmpty())
	{
		m_selectionAutoScrollTimer->stop();
		return;
	}
	const QRect viewportRect(m_output->viewport()->mapToGlobal(QPoint(0, 0)), m_output->viewport()->size());
	if (globalPos.y() < viewportRect.top() || globalPos.y() > viewportRect.bottom())
	{
		if (!m_selectionAutoScrollTimer->isActive())
			m_selectionAutoScrollTimer->start();
	}
	else
		m_selectionAutoScrollTimer->stop();
}

void WorldView::nativeOutputSelectionAutoScrollTick()
{
	if (!m_selectionAutoScrollTimer->isActive())
		return;
	const QWidget *const topLevel = window();
	const QWindow *const owner    = topLevel->windowHandle();
	if (!nativeOutputInteractionActive() || !m_outputPresentationExposed || topLevel->isMinimized() ||
	    !owner || !owner->isExposed() || (QGuiApplication::mouseButtons() & Qt::LeftButton) == Qt::NoButton)
	{
		m_selectionAutoScrollTimer->stop();
		m_nativeOutputSelection.dragging     = false;
		m_nativeOutputWordSelectionCandidate = {};
		return;
	}

	const QPoint globalPos = QCursor::pos();
	updateNativeOutputSelectionAutoScroll(globalPos);
	if (!m_selectionAutoScrollTimer->isActive())
		return;

	static_cast<void>(synchronizePendingOutputScrollPosition());
	applyPendingNativeSelectionRenderDelta(nativeOutputRenderLines());
	updateNativeOutputSelectionAutoScroll(globalPos);
	if (!m_selectionAutoScrollTimer->isActive())
		return;

	const QRect  viewportRect(m_output->viewport()->mapToGlobal(QPoint(0, 0)), m_output->viewport()->size());
	const qint64 distance =
	    static_cast<qint64>(globalPos.y()) - qBound(viewportRect.top(), globalPos.y(), viewportRect.bottom());
	const int lineCount = static_cast<int>(std::min<qint64>(10, 1 + qAbs(distance) / 20));
	scrollOutputLines(distance < 0 ? -lineCount : lineCount);

	applyPendingNativeSelectionRenderDelta(nativeOutputRenderLines());
	if (!m_nativeOutputSelection.dragging || !nativeOutputInteractionActive())
	{
		m_selectionAutoScrollTimer->stop();
		return;
	}
	NativeOutputPosition position;
	if (!nativeOutputDragHitTestGlobal(globalPos, position))
	{
		m_selectionAutoScrollTimer->stop();
		return;
	}
	setNativeOutputSelection(m_nativeOutputSelection.sourceView, m_nativeOutputSelection.anchor, position,
	                         true);
	updateNativeOutputSelectionAutoScroll(globalPos);
}

void WorldView::addHyperlinkToHistory(const QString &text)
{
	if (!m_hyperlinkAddsToCommandHistory)
		return;
	addToHistory(text);
}

void WorldView::appendOutputText(const QString &text, bool newLine)
{
	appendOutputTextInternal(text, newLine, true, WorldRuntime::LineOutput);
}

void WorldView::appendOutputTextStyled(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
                                       bool newLine)
{
	appendOutputTextInternal(text, newLine, true, WorldRuntime::LineOutput, spans);
}

void WorldView::appendNoteText(const QString &text, bool newLine)
{
	if (!m_runtime || text.isEmpty())
	{
		appendOutputTextInternal(text, newLine, true, WorldRuntime::LineNote);
		return;
	}

	const unsigned short    noteStyle = m_runtime->noteStyle();
	const long              foreValue = m_runtime->noteColourFore();
	const long              backValue = m_runtime->noteColourBack();
	WorldRuntime::StyleSpan span;
	span.length    = sizeToInt(text.size());
	span.fore      = QColor(static_cast<int>(foreValue & 0xFF), static_cast<int>((foreValue >> 8) & 0xFF),
	                        static_cast<int>((foreValue >> 16) & 0xFF));
	span.back      = QColor(static_cast<int>(backValue & 0xFF), static_cast<int>((backValue >> 8) & 0xFF),
	                        static_cast<int>((backValue >> 16) & 0xFF));
	span.bold      = (noteStyle & 0x0001) != 0;
	span.underline = (noteStyle & 0x0002) != 0;
	span.blink     = (noteStyle & 0x0004) != 0;
	span.inverse   = (noteStyle & 0x0008) != 0;
	span.changed   = true;
	appendOutputTextInternal(text, newLine, true, WorldRuntime::LineNote, {span});
}

void WorldView::appendNoteTextStyled(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
                                     bool newLine)
{
	if (!m_runtime || spans.isEmpty())
	{
		appendNoteText(text, newLine);
		return;
	}

	QVector<WorldRuntime::StyleSpan> normalized    = spans;
	const long                       noteForeValue = m_runtime->noteColourFore();
	const long                       noteBackValue = m_runtime->noteColourBack();
	const QColor                     noteFore(static_cast<int>(noteForeValue & 0xFF),
	                                          static_cast<int>((noteForeValue >> 8) & 0xFF),
	                                          static_cast<int>((noteForeValue >> 16) & 0xFF));
	const QColor                     noteBack(static_cast<int>(noteBackValue & 0xFF),
	                                          static_cast<int>((noteBackValue >> 8) & 0xFF),
	                                          static_cast<int>((noteBackValue >> 16) & 0xFF));
	for (WorldRuntime::StyleSpan &span : normalized)
	{
		if (!span.fore.isValid())
			span.fore = noteFore;
		if (!span.back.isValid())
			span.back = noteBack;
	}
	appendOutputTextInternal(text, newLine, true, WorldRuntime::LineNote, normalized);
}

void WorldView::appendHorizontalRule()
{
	appendOutputTextInternal(QString(), true, true, WorldRuntime::LineHorizontalRule);
}

QString WorldView::pasteCommand(const QString &text)
{
	if (!m_commandInteractionEnabled || !m_input)
		return {};

	QTextCursor   cursor  = m_input->textCursor();
	const int     start   = cursor.selectionStart();
	const int     end     = cursor.selectionEnd();
	const QString current = m_input->toPlainText();
	QString       selected;
	if (end > start)
		selected = current.mid(start, end - start);
	if (text.isEmpty())
		return selected;
	cursor.insertText(text);
	m_input->setTextCursor(cursor);
	m_inputChanged = true;
	requestInputViewportSync();
	return selected;
}

QString WorldView::pushCommand()
{
	if (!m_commandInteractionEnabled || !m_input)
		return {};
	const QString command     = m_input->toPlainText();
	const bool    savedNoEcho = m_noEcho;
	m_noEcho                  = false;
	addToHistory(command);
	m_noEcho = savedNoEcho;

	setInputText(QString(), false);
	resetHistoryRecall();
	return command;
}

namespace
{
	void forceOpaqueMenu(QMenu *menu)
	{
		if (!menu)
			return;

		const QPalette appPalette      = QApplication::palette();
		QColor         base            = appPalette.color(QPalette::Base);
		QColor         text            = appPalette.color(QPalette::Text);
		QColor         highlight       = appPalette.color(QPalette::Highlight);
		QColor         highlightedText = appPalette.color(QPalette::HighlightedText);

		if (!base.isValid())
			base = QColor(40, 40, 40);
		if (!text.isValid())
			text = QColor(230, 230, 230);
		if (!highlight.isValid())
			highlight = QColor(60, 120, 200);
		if (!highlightedText.isValid())
			highlightedText = QColor(255, 255, 255);

		base.setAlpha(255);
		text.setAlpha(255);
		highlight.setAlpha(255);
		highlightedText.setAlpha(255);

		QPalette palette = menu->palette();
		palette.setColor(QPalette::Window, base);
		palette.setColor(QPalette::Base, base);
		palette.setColor(QPalette::Text, text);
		palette.setColor(QPalette::WindowText, text);
		menu->setPalette(palette);
		menu->setWindowOpacity(1.0);
		menu->setAttribute(Qt::WA_TranslucentBackground, false);
		// Allow right-clicks that dismiss one menu to be replayed so a new context
		// menu can open immediately at the clicked location (expected behavior).
		menu->setAttribute(Qt::WA_NoMouseReplay, false);
		menu->setStyleSheet(QStringLiteral("QMenu { background-color: %1; color: %2; } "
		                                   "QMenu::item:selected { background-color: %3; color: %4; }")
		                        .arg(base.name(), text.name(), highlight.name(), highlightedText.name()));
	}

} // namespace

void WorldView::commitPendingInlineInputBreak()
{
	if (m_runtime)
		m_runtime->finalizePendingInputLineHardReturn();
	if (!m_runtime)
	{
		appendStandaloneOutputEntry(QString(), {}, true, WorldRuntime::LineOutput,
		                            QDateTime::currentDateTimeUtc());
		m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::Standalone;
		m_nativeRenderModel->m_nativeRenderLineCacheValid  = false;
		requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
	}
	else
	{
		markNativeRuntimeTailRestitchPending();
	}
	m_breakBeforeNextServerOutput = false;
}

void WorldView::echoInputText(const QString &text)
{
	if (!m_displayMyInput || !m_output)
		return;
	QString trimmed = text;
	if (trimmed.endsWith(QStringLiteral("\r\n")))
		trimmed.chop(2);
	if (m_echoForceTerminatesPartialPrompts && m_runtime &&
	    WorldRuntime::isInteractiveActionSource(m_runtime->currentActionSource()))
		static_cast<void>(commitPendingIncomingPartialOutput());

	bool keepOnSameLine = m_keepCommandsOnSameLine;
	if (keepOnSameLine && m_runtime &&
	    !WorldRuntime::isInteractiveActionSource(m_runtime->currentActionSource()))
		keepOnSameLine = false;
	const bool                       appendToCurrentLine = keepOnSameLine && !m_breakBeforeNextServerOutput;
	QVector<WorldRuntime::StyleSpan> echoSpans;
	bool                             reopenedPresentedHardReturn = false;
	if (m_runtime)
		echoSpans = m_runtime->inputEchoStyleSpans(trimmed);
	if (m_runtime)
		reopenedPresentedHardReturn =
		    m_runtime->prepareInputEchoForDisplay(trimmed, echoSpans, appendToCurrentLine);

	if (keepOnSameLine)
	{
		bool insertedBreakBeforeEcho = false;
		if (m_breakBeforeNextServerOutput)
		{
			commitPendingInlineInputBreak();
			insertedBreakBeforeEcho = true;
		}
		if (m_runtime)
		{
			const bool finalizeEchoLine = !insertedBreakBeforeEcho;
			if (reopenedPresentedHardReturn)
				markNativeRuntimeTailRestitchPending();
			appendOutputTextInternal(trimmed, false, true, WorldRuntime::LineInput, echoSpans);
			if (finalizeEchoLine)
				commitPendingInlineInputBreak();
			else
				m_breakBeforeNextServerOutput = true;
		}
		else
		{
			const bool finalizeEchoLine = !insertedBreakBeforeEcho;
			if (!insertedBreakBeforeEcho)
			{
				if (!m_nativeStandaloneOutputLines.isEmpty() &&
				    m_nativeStandaloneOutputLines.last().hardReturn)
				{
					m_nativeStandaloneOutputLines.last().hardReturn    = false;
					m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::Standalone;
					m_nativeRenderModel->m_nativeRenderLineCacheValid  = false;
				}
			}
			appendOutputTextInternal(trimmed, false, true, WorldRuntime::LineInput, echoSpans);
			if (finalizeEchoLine)
				commitPendingInlineInputBreak();
			else
				m_breakBeforeNextServerOutput = true;
		}
	}
	else
		appendOutputTextInternal(trimmed, true, true, WorldRuntime::LineInput, echoSpans);

	// Echoed command text is now committed output. Do not let subsequent partial
	// server updates replace this region.
	m_hasPartialOutput    = false;
	m_partialOutputStart  = 0;
	m_partialOutputLength = 0;
}

QStringList WorldView::outputLines() const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	QStringList                    result;
	result.reserve(lines.size());
	for (const NativeOutputRenderLine &line : lines)
		result.push_back(line.text);
	return result;
}

void WorldView::syncOutputTextVisibilityForNativeCanvas() const
{
	const bool nativeCanvasVisible        = m_nativeOutputCanvas && m_nativeOutputCanvas->isVisible();
	const bool runtimeAttachedMain        = m_runtime && m_runtime->view() == this;
	bool       hasRenderableNativeContent = false;
	if (nativeCanvasVisible)
	{
		const bool usesRuntimeLines =
		    m_runtime && (runtimeAttachedMain || m_nativeRenderModel->m_nativeRenderLineCacheSource !=
			                                         NativeRenderCacheSource::Standalone);
		const bool hasRuntimeLines    = usesRuntimeLines && m_runtime && !m_runtime->lines().isEmpty();
		const bool hasStandaloneLines = !usesRuntimeLines && !m_nativeStandaloneOutputLines.isEmpty();
		// Cached runtime lines are renderable only when runtime lines currently exist.
		// Otherwise, they may be stale across startup/reload transitions.
		const bool hasCachedLines =
		    !m_nativeRenderModel->m_nativeRenderLineCache.isEmpty() &&
		    (m_nativeRenderModel->m_nativeRenderLineCacheSource == NativeRenderCacheSource::Standalone ||
			 hasRuntimeLines);
		hasRenderableNativeContent = hasRuntimeLines || hasStandaloneLines || hasCachedLines ||
		                             m_nativeRenderModel->m_nativeHasPartialOutput ||
		                             !m_nativeRenderModel->m_nativePartialOutputText.isEmpty();
	}
	// Runtime-attached world views always render through the native canvas path.
	// Keep text widgets suppressed whenever the native canvas is visible.
	const bool suppressTextPaint = nativeCanvasVisible && (runtimeAttachedMain || hasRenderableNativeContent);
	auto       syncView          = [suppressTextPaint](WrapTextBrowser *view)
	{
		if (!view)
			return;
		view->setProperty("qmud_native_text_suppressed", suppressTextPaint);
		view->update();
		if (QWidget *const viewport = view->viewport())
			viewport->update();
	};
	syncView(m_output);
	syncView(m_liveOutput);
}

bool WorldView::hasOutputSelection() const
{
	int startLine   = 0;
	int startColumn = 0;
	int endLine     = 0;
	int endColumn   = 0;
	return nativeOutputSelectionBounds(startLine, startColumn, endLine, endColumn);
}

bool WorldView::hasInputSelection() const
{
	if (!m_input)
		return false;
	return m_input->textCursor().hasSelection();
}

QString WorldView::currentHoveredHyperlink() const
{
	return m_hoveredHyperlinkHref;
}

void WorldView::applyHoveredHyperlink(const QString &href)
{
	const QString normalized = m_commandInteractionEnabled ? href.trimmed() : QString();
	if (normalized == m_hoveredHyperlinkHref)
		return;
	m_hoveredHyperlinkHref = normalized;
	emit hyperlinkHighlighted(m_hoveredHyperlinkHref);
	if (m_hoveredHyperlinkHref.isEmpty())
	{
		if (m_anchorHoverActive)
			QToolTip::hideText();
		m_anchorHoverActive = false;
	}
	else
	{
		m_anchorHoverActive = true;
	}
}

void WorldView::refreshHoveredHyperlinkFromCursor()
{
	WrapTextBrowser     *view = nullptr;
	NativeOutputPosition position;
	QString              href;
	const QPoint         cursorPos = QCursor::pos();
	if (!nativeOutputHitTestGlobal(cursorPos, view, position, &href, nullptr, true))
	{
		applyHoveredHyperlink(QString());
		return;
	}
	applyHoveredHyperlink(href);
}

bool WorldView::hyperlinkHoverActive() const
{
	return !m_hoveredHyperlinkHref.isEmpty();
}

bool WorldView::isAtBufferEnd() const
{
	if (!m_output)
		return true;
	const NativeOutputScrollState state = nativeOutputScrollState(m_output);
	if (!state.valid)
		return true;
	return state.value >= nativeSplitTopScrollSeamValue(state.maximum);
}

void WorldView::selectOutputLine(int zeroBasedLine) const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return;

	const int boundedLine = qBound(0, zeroBasedLine, sizeToInt(lines.size()) - 1);
	const int textSize    = sizeToInt(lines.at(boundedLine).text.size());
	const_cast<WorldView *>(this)->setNativeOutputSelection(m_output, {boundedLine, 0},
	                                                        {boundedLine, textSize}, false);
}

void WorldView::selectOutputRange(int zeroBasedLine, int startColumn, int endColumn) const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return;

	zeroBasedLine      = qBound(0, zeroBasedLine, sizeToInt(lines.size()) - 1);
	const int textSize = sizeToInt(lines.at(zeroBasedLine).text.size());
	startColumn        = qBound(0, startColumn, textSize);
	endColumn          = qBound(startColumn, endColumn, textSize);
	const_cast<WorldView *>(this)->setNativeOutputSelection(m_output, {zeroBasedLine, startColumn},
	                                                        {zeroBasedLine, endColumn}, false);

	if (m_commandInteractionEnabled && zeroBasedLine < lines.size())
	{
		const NativeOutputPosition position{zeroBasedLine, startColumn};
		m_outputKeyboardReview =
		    OutputKeyboardReview{.position    = position,
			                     .source      = captureOutputKeyboardReviewSource(lines, position),
			                     .pendingFind = true};
	}
	else
		m_outputKeyboardReview.reset();

	if (!m_output || !m_output->viewport())
		return;

	QScrollBar *const bar = m_output->verticalScrollBar();
	if (!bar)
		return;

	const QRect viewportRect = m_output->viewport()->rect();
	if (viewportRect.isEmpty())
		return;

	const bool  wrapEnabled          = m_output->lineWrapMode() != WrapTextBrowser::NoWrap;
	const int   wrapWidthPixels      = nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int   localWrapWidthPixels = nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
	const int   lineSpacingSetting   = qMax(0, m_lineSpacing);
	const QFont layoutFont           = m_output->font();
	ensureNativeLayoutCaches(lines, wrapWidthPixels, localWrapWidthPixels, lineSpacingSetting, layoutFont);
	const bool layoutHeightChanged =
	    ensureNativeLayoutRange(lines, zeroBasedLine, zeroBasedLine, wrapWidthPixels, localWrapWidthPixels,
		                        lineSpacingSetting, layoutFont);
	if (layoutHeightChanged)
		syncNativeOutputScrollBarsFromLayout(lines, false);

	if (m_nativeLayoutHeightIndex.size() != lines.size())
		return;

	const int lineTop = qMax(0, static_cast<int>(std::floor(nativeLayoutCumulativeHeightAt(zeroBasedLine))));
	const int lineBottom =
	    qMax(lineTop + 1, static_cast<int>(std::ceil(nativeLayoutCumulativeHeightAt(zeroBasedLine + 1))));

	const NativeOutputScrollState scrollState = nativeOutputScrollState(m_output);
	if (!scrollState.valid)
		return;
	const int currentTop    = scrollState.value;
	const int pageStep      = qMax(1, scrollState.pageStep);
	const int currentBottom = currentTop + pageStep;
	int       target        = currentTop;
	if (lineTop < currentTop)
		target = lineTop;
	else if (lineBottom > currentBottom)
		target = lineBottom - pageStep;

	target = qBound(scrollState.minimum, target, scrollState.maximum);
	const_cast<WorldView *>(this)->setSemanticOutputScrollPosition(bar, target);
	const_cast<WorldView *>(this)->syncOutputScrollbackReviewState(false);
	notifyAccessibleOutputSelectionReviewTarget(lines, zeroBasedLine, startColumn, endColumn);
}

void WorldView::setOutputSelection(int startLine, int endLine, int startColumn, int endColumn) const
{
	if (m_runtimeOutputMutationBatchDepth > 0 && !m_outputProjectionActive)
	{
		auto                      *self              = const_cast<WorldView *>(this);
		const auto                 previousSelection = m_nativeOutputSelection;
		const quint64              completedRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		NativeOutputSelectionState selected;
		self->withCallbackOutputProjection(
		    [self, startLine, endLine, startColumn, endColumn, &selected](const NativeOutputRenderLines &)
		    {
			    self->setOutputSelection(startLine, endLine, startColumn, endColumn);
			    selected = self->m_outputProjectionState->selection;
		    });
		// A temporary revision can be reused by a later query with different pending content.
		selected.usesPendingOutputCoordinates = selected.renderRevision != completedRevision;
		selected.anchorSourceResolutionPending |= selected.usesPendingOutputCoordinates;
		selected.cursorSourceResolutionPending |= selected.usesPendingOutputCoordinates;
		self->m_nativeOutputSelection               = std::move(selected);
		self->m_nativeSelectionPendingHeadTrimLines = 0;
		if (m_nativeOutputSelection.hasSelection)
			self->m_lastOutputSelectionView = m_nativeOutputSelection.sourceView;
		else if (m_lastOutputSelectionView == m_nativeOutputSelection.sourceView)
			self->m_lastOutputSelectionView = nullptr;
		self->publishNativeOutputSelectionChange(previousSelection);
		self->requestSemanticOutputRepaint(SemanticOutputRepaint::PresentationVisible);
		return;
	}

	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (lines.isEmpty())
		return;

	if (startLine < 1)
		startLine = 1;
	if (endLine < 1)
		endLine = 1;
	if (endLine < startLine)
		qSwap(endLine, startLine);

	const int lineCount = sizeToInt(lines.size());
	startLine           = qMin(startLine, lineCount);
	endLine             = qMin(endLine, lineCount);

	startColumn = qMax(1, startColumn);
	endColumn   = qMax(1, endColumn);

	const int startLineZero = startLine - 1;
	const int endLineZero   = endLine - 1;
	const int startColZero  = qMin(startColumn - 1, sizeToInt(lines.at(startLineZero).text.size()));
	const int endColZero    = qMin(endColumn - 1, sizeToInt(lines.at(endLineZero).text.size()));

	const_cast<WorldView *>(this)->setNativeOutputSelection(m_output, {startLineZero, startColZero},
	                                                        {endLineZero, endColZero}, false);
}

int WorldView::setOutputScroll(int position, bool visible)
{
	if (!m_output)
		return eBadParameter;
	const bool visibilityChanged = m_outputScrollBarWanted != visible;
	m_outputScrollBarWanted      = visible;

	if (m_outputPresentationExposed && m_outputScrollBar)
		m_outputScrollBar->setVisible(visible);
	if (m_outputPresentationExposed && visibilityChanged && m_outputContainer && m_outputContainer->layout())
		static_cast<void>(m_outputContainer->layout()->activate());

	QScrollBar *bar = m_output->verticalScrollBar();
	if (!bar)
		return eBadParameter;
	const int previousPosition = outputScrollPosition();
	bool      positionChanged  = false;

	if (position != -2)
	{
		m_nativeRuntimeOutputPresentationFollowTail = false;
		m_readyOutputPresentationFollowTail         = false;
		m_readyOutputPresentationNeedsLayout        = true;
		static_cast<void>(synchronizePendingOutputScrollPosition());
		const NativeOutputScrollState scrollState = nativeOutputScrollState(m_output);
		int                           target      = position;
		if (position == -1)
			target = scrollState.maximum;
		if (target < scrollState.minimum)
			target = scrollState.minimum;
		if (target > scrollState.maximum)
			target = scrollState.maximum;
		positionChanged = setSemanticOutputScrollPosition(bar, target, false);
		syncOutputScrollbackReviewState();
	}
	if (visibilityChanged || (!positionChanged && outputScrollPosition() != previousPosition))
		notifySemanticOutputViewportChanged(false);
	if (visibilityChanged)
		emit callbackCommandUiPresentationChanged();
	return eOK;
}

int WorldView::synchronizePendingOutputScrollPosition()
{
	if (!m_nativeRuntimeOutputPresentationQueued && !m_readyOutputPresentationNeedsLayout &&
	    !m_readyOutputPresentationFollowTail)
	{
		// Completed presentation can precede its widget paint and leave layout work outstanding.
		syncNativeOutputScrollBarsFromLayout(nativeOutputRenderLines(), true);
		return outputScrollPosition();
	}

	QScopedValueRollback presenting(m_presentingCompletedOutput, true);
	const quint64        outputRevision     = m_eligibleIncomingOutputRevision;
	const bool           miniWindowsReady   = std::exchange(m_readyIncomingMiniWindowPresentation, false);
	m_readyOutputPresentationPending        = false;
	const bool followTail                   = m_readyOutputPresentationFollowTail;
	m_nativeRuntimeOutputPresentationQueued = false;
	m_readyOutputPresentationNeedsLayout    = false;
	m_readyOutputPresentationFollowTail     = false;
	static_cast<void>(synchronizeNativeRuntimeOutputPresentation(true, followTail));
	finalizeNativeOutputPresentationUpdate(outputRevision, miniWindowsReady);
	return outputScrollPosition();
}

bool WorldView::doOutputFind(bool again)
{
	if (!m_runtime)
		return false;

	if (!m_outputFind)
		m_outputFind.reset(new OutputFindState());

	OutputFindState &state = *m_outputFind;
	QString          findText;
	const bool       repeatSearch = again && !state.history.isEmpty();
	if (!repeatSearch)
	{
		FindDialog dlg(state.history);
		dlg.setTitleText(state.title);
		if (!state.history.isEmpty())
			dlg.setFindText(state.history.front());
		dlg.setMatchCase(state.matchCase);
		dlg.setForwards(state.forwards);
		dlg.setRegexp(state.regexp);

		if (dlg.execModal() != QDialog::Accepted)
			return false;

		state.matchCase = dlg.matchCase();
		state.forwards  = dlg.forwards();
		state.regexp    = dlg.regexp();
		findText        = dlg.findText();

		if (!findText.isEmpty() && (state.history.isEmpty() || state.history.front() != findText))
			state.history.prepend(findText);

		state.lastFindText          = findText;
		state.cursorValid           = false;
		state.cursorNeedsResolution = false;
		state.cursorRemoved         = false;
		state.exhausted             = false;
		state.startColumn           = -1;
		state.endColumn             = -1;
		state.gapFirstLine          = 0;
		state.gapLastLineExclusive  = 0;
		state.gapStartColumn        = 0;
		state.gapEndColumn          = 0;
		state.gapHasColumns         = false;
		state.lineIdentity          = {};
		state.startSourcePosition   = {};
		state.endSourcePosition     = {};
		state.renderRevision        = m_nativeRenderModel->m_nativeRenderLineCacheRevision;

		if (state.regexp)
		{
			QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption;
			if (!state.matchCase)
				options |= QRegularExpression::CaseInsensitiveOption;
			state.regex = QRegularExpression(findText, options);
			if (!state.regex.isValid())
			{
				QMessageBox::warning(
				    this, QStringLiteral("Find"),
				    QStringLiteral("Regular expression error: %1").arg(state.regex.errorString()));
				return false;
			}
		}
	}
	else
	{
		state.lastFindText = state.history.front();
		findText           = state.lastFindText;
	}

	const NativeOutputRenderLines &lines      = nativeOutputRenderLines();
	const int                      totalLines = sizeToInt(lines.size());
	QVector<QPair<int, int>>       matches;
	auto                           findMatches = [&state, &findText, &matches](const QString &line)
	{
		matches.clear();
		if (state.regexp)
		{
			QRegularExpressionMatchIterator it = state.regex.globalMatch(line);
			while (it.hasNext())
			{
				const QRegularExpressionMatch match = it.next();
				if (!match.hasMatch())
					continue;
				const int start = sizeToInt(match.capturedStart());
				const int end   = sizeToInt(match.capturedEnd());
				if (start >= 0 && end >= start)
					matches.push_back(qMakePair(start, end));
				if (end >= sizeToInt(line.size()))
					break;
			}
			return;
		}

		const Qt::CaseSensitivity sensitivity = state.matchCase ? Qt::CaseSensitive : Qt::CaseInsensitive;
		const int                 lineSize    = sizeToInt(line.size());
		int                       start       = 0;
		while (true)
		{
			const qsizetype index = line.indexOf(findText, start, sensitivity);
			if (index < 0)
				break;
			const int indexInt = sizeToInt(index);
			const int end      = indexInt + sizeToInt(findText.size());
			matches.push_back(qMakePair(indexInt, end));
			start = qMax(end, start + 1);
			if (start >= lineSize)
				break;
		}
	};
	auto selectMatch = [this, &state, &lines](const int lineIndex, const QPair<int, int> &match)
	{
		state.cursorValid           = true;
		state.cursorNeedsResolution = false;
		state.cursorRemoved         = false;
		state.exhausted             = false;
		state.currentLine           = lineIndex;
		state.startColumn           = match.first;
		state.endColumn             = match.second;
		state.gapFirstLine          = lineIndex;
		state.gapLastLineExclusive  = lineIndex + 1;
		state.gapStartColumn        = match.first;
		state.gapEndColumn          = match.second;
		state.gapHasColumns         = true;
		state.lineIdentity =
		    nativeOutputIdentityForPosition(lines, NativeOutputPosition{lineIndex, match.first});
		if (match.first == match.second)
		{
			const NativeOutputSourceAnchorGravity gravity = state.forwards
			                                                    ? NativeOutputSourceAnchorGravity::Right
			                                                    : NativeOutputSourceAnchorGravity::Left;
			state.startSourcePosition =
			    captureNativeOutputSourceAnchor(lines, {lineIndex, match.first}, !state.forwards, gravity);
			state.endSourcePosition = state.startSourcePosition;
		}
		else
		{
			state.startSourcePosition = captureNativeOutputSourceAnchor(
			    lines, {lineIndex, match.first}, false, NativeOutputSourceAnchorGravity::Right);
			state.endSourcePosition = captureNativeOutputSourceAnchor(lines, {lineIndex, match.second}, true,
			                                                          NativeOutputSourceAnchorGravity::Left);
		}
		state.renderRevision = m_nativeRenderModel->m_nativeRenderLineCacheRevision;
		selectOutputRange(lineIndex, match.first, match.second);
	};

	int currentLine = state.forwards ? 0 : totalLines - 1;
	if (repeatSearch && state.exhausted)
		currentLine = state.forwards ? totalLines : -1;
	else if (repeatSearch && state.cursorValid)
	{
		bool previousMatchResolved = !state.cursorRemoved && !state.cursorNeedsResolution;
		if (state.cursorNeedsResolution)
		{
			NativeOutputPosition position{state.currentLine, state.startColumn};
			const bool           identityRemapped =
			    remapNativeOutputPosition(position, state.lineIdentity, lines, state.currentLine);
			bool                 remapped = identityRemapped;
			NativeOutputPosition mappedStart{position};
			NativeOutputPosition mappedEnd{position.line, state.endColumn};
			if (state.startSourcePosition.valid && state.endSourcePosition.valid)
			{
				QHash<int, QVector<NativeOutputSourceFragment>> fragmentCache;
				const int expectedLine   = identityRemapped ? position.line : state.currentLine;
				const int candidateFirst = qBound(0, state.gapFirstLine, totalLines);
				const int candidateLast  = qBound(candidateFirst, state.gapLastLineExclusive, totalLines);
				auto      resolveSource =
				    [this, &lines, &fragmentCache, expectedLine, candidateFirst, candidateLast,
					 totalLines](NativeOutputSourceAnchor &anchor, NativeOutputPosition &mappedPosition)
				{
					if (resolveNativeOutputSourceAnchor(anchor, lines, expectedLine, candidateFirst,
					                                    candidateLast, mappedPosition, &fragmentCache))
					{
						return true;
					}
					return resolveNativeOutputSourceAnchor(anchor, lines, expectedLine, 0, totalLines,
					                                       mappedPosition, &fragmentCache);
				};
				const bool startRemapped = resolveSource(state.startSourcePosition, mappedStart);
				const bool endRemapped   = resolveSource(state.endSourcePosition, mappedEnd);
				remapped                 = startRemapped && endRemapped;
				if (remapped)
				{
					if (mappedStart.line > mappedEnd.line ||
					    (mappedStart.line == mappedEnd.line && mappedStart.column > mappedEnd.column))
					{
						qSwap(mappedStart, mappedEnd);
					}
					state.gapFirstLine         = mappedStart.line;
					state.gapLastLineExclusive = mappedEnd.line + 1;
					state.gapStartColumn       = mappedStart.column;
					state.gapEndColumn         = mappedEnd.column;
					state.gapHasColumns        = true;
					position                   = mappedStart;
					state.startColumn          = mappedStart.column;
					state.endColumn            = mappedEnd.column;
				}
			}
			else if (remapped)
			{
				mappedStart = position;
				mappedEnd   = {position.line, state.endColumn};
			}

			if (remapped && mappedStart.line == mappedEnd.line && mappedStart.line >= 0 &&
			    mappedStart.line < totalLines)
			{
				findMatches(lines.at(mappedStart.line).text);
				previousMatchResolved =
				    std::ranges::find(matches, qMakePair(state.startColumn, state.endColumn)) !=
				    matches.end();
			}
			state.cursorNeedsResolution = false;
			state.cursorRemoved         = !previousMatchResolved;
			if (previousMatchResolved)
			{
				state.currentLine  = mappedStart.line;
				state.lineIdentity = nativeOutputIdentityForPosition(lines, mappedStart);
			}
			else if (!remapped)
				state.gapHasColumns = false;
		}

		if (previousMatchResolved)
		{
			currentLine = state.currentLine;
			if (currentLine >= 0 && currentLine < totalLines)
			{
				const NativeOutputRenderLine &line = lines.at(currentLine);
				findMatches(line.text);
				const auto previousMatch = qMakePair(state.startColumn, state.endColumn);
				const auto previousIt    = std::ranges::find(matches, previousMatch);
				if (previousIt != matches.end())
				{
					const qsizetype previousIndex = previousIt - matches.begin();
					const qsizetype nextIndex     = previousIndex + (state.forwards ? 1 : -1);
					if (nextIndex >= 0 && nextIndex < matches.size())
					{
						selectMatch(currentLine, matches.at(nextIndex));
						return true;
					}
				}
				currentLine += state.forwards ? 1 : -1;
			}
		}
		else if (state.gapHasColumns)
			currentLine = state.forwards ? state.gapLastLineExclusive - 1 : state.gapFirstLine;
		else
			currentLine = state.forwards ? state.gapLastLineExclusive : state.gapFirstLine - 1;
	}

	MainWindowHost                  *main = resolveMainWindowHost(window());
	std::unique_ptr<QProgressDialog> progress;
	const int                        remaining = state.forwards ? (totalLines - currentLine) : currentLine;
	if (remaining > 500)
	{
		progress = std::make_unique<QProgressDialog>(QStringLiteral("Finding: %1").arg(findText),
		                                             QStringLiteral("Cancel"), 0, totalLines, this);
		progress->setWindowTitle(QStringLiteral("Finding..."));
		progress->setAutoClose(true);
		progress->setAutoReset(false);
		progress->setMinimumDuration(0);
	}
	auto wrapUp = [&]
	{
		if (main)
			main->setStatusNormal();
		if (progress)
			progress->close();
	};
	auto notFound = [&](bool againSearch)
	{
		const QString typeLabel =
		    state.regexp ? QStringLiteral("regular expression") : QStringLiteral("text");
		const QString suffix = againSearch ? QStringLiteral(" again.") : QStringLiteral(".");
		state.exhausted      = true;
		QMessageBox::information(
		    this, QStringLiteral("Find"),
		    QStringLiteral("The %1 \"%2\" was not found%3").arg(typeLabel, findText, suffix));
		wrapUp();
	};

	if (totalLines <= 0)
	{
		notFound(repeatSearch);
		return false;
	}

	if (main)
		main->setStatusMessageNow(QStringLiteral("Finding: %1").arg(findText));

	int milestone = 0;
	while (currentLine >= 0 && currentLine < totalLines)
	{
		const NativeOutputRenderLine &line = lines.at(currentLine);
		findMatches(line.text);
		++milestone;

		if (progress && milestone > 31)
		{
			milestone       = 0;
			const int value = state.forwards ? currentLine : (totalLines - currentLine);
			progress->setValue(qBound(0, value, totalLines));
			if (progress->wasCanceled())
			{
				wrapUp();
				return false;
			}
		}

		if (!matches.isEmpty())
		{
			auto match = matches.cend();
			if (state.forwards)
			{
				match = matches.cbegin();
				if (state.cursorRemoved && state.gapHasColumns &&
				    currentLine == state.gapLastLineExclusive - 1)
				{
					match = std::ranges::find_if(matches, [&state](const QPair<int, int> &candidate)
					                             { return candidate.first >= state.gapEndColumn; });
				}
			}
			else
			{
				const auto reverseMatch =
				    state.cursorRemoved && state.gapHasColumns && currentLine == state.gapFirstLine
				        ? std::ranges::find_if(matches | std::views::reverse,
				                               [&state](const QPair<int, int> &candidate)
				                               { return candidate.second <= state.gapStartColumn; })
				        : matches.rbegin();
				if (reverseMatch != matches.rend())
					match = std::prev(reverseMatch.base());
			}
			if (match != matches.cend())
			{
				selectMatch(currentLine, *match);
				wrapUp();
				return true;
			}
		}

		currentLine += state.forwards ? 1 : -1;
	}

	notFound(repeatSearch);
	return false;
}

void WorldView::setOutputFindDirection(bool forwards)
{
	if (!m_outputFind)
		m_outputFind.reset(new OutputFindState());
	if (m_outputFind->forwards != forwards)
		m_outputFind->exhausted = false;
	m_outputFind->forwards = forwards;
}

bool WorldView::hasOutputFindHistory() const
{
	if (!m_outputFind)
		return false;
	return !m_outputFind->history.isEmpty();
}

CommandHistoryFindState *WorldView::commandHistoryFindState()
{
	if (!m_commandHistoryFind)
		m_commandHistoryFind.reset(new CommandHistoryFindState());
	return m_commandHistoryFind.data();
}

QStringList WorldView::commandHistoryList() const
{
	QStringList list;
	list.reserve(m_history.size());
	for (const QString &entry : m_history)
		list.append(entry);
	return list;
}

void WorldView::setCommandHistoryList(const QStringList &historyEntries)
{
	m_history.clear();
	if (m_historyLimit > 0)
	{
		const auto      limit = static_cast<qsizetype>(m_historyLimit);
		const qsizetype start = qMax<qsizetype>(0, historyEntries.size() - limit);
		for (qsizetype i = start; i < historyEntries.size(); ++i)
			m_history.push_back(historyEntries.at(i));
	}
	m_lastCommand = m_history.isEmpty() ? QString() : m_history.last();
	resetHistoryRecall();
	if (m_commandHistoryFind)
	{
		m_commandHistoryFind->currentLine = 0;
		m_commandHistoryFind->again       = false;
	}
}

void WorldView::clearCommandHistory()
{
	m_history.clear();
	m_lastCommand.clear();
	resetHistoryRecall();
	if (m_commandHistoryFind)
	{
		m_commandHistoryFind->currentLine = 0;
		m_commandHistoryFind->again       = false;
	}
}

bool WorldView::hasCommandHistory() const
{
	return !m_history.isEmpty();
}

void WorldView::sendCommandFromHistory(const QString &text)
{
	if (!m_commandInteractionEnabled || text.isEmpty())
		return;
	emit sendText(text);
	if (m_autoRepeat)
	{
		setInputText(text);
		if (m_input)
			m_input->selectAll();
	}
	else if (m_input)
	{
		setInputText(QString(), false);
	}
	resetHistoryRecall();
}

void WorldView::showCommandHistoryDialog()
{
	QStringList historyList = commandHistoryList();
	if (historyList.isEmpty())
		return;

	CommandHistoryDialog dlg(this);
	dlg.m_msgList          = &historyList;
	dlg.m_sendview         = this;
	dlg.m_pHistoryFindInfo = commandHistoryFindState();
	dlg.populateList();
	dlg.exec();
}

QString WorldView::wordUnderCursor() const
{
	WrapTextBrowser     *view = nullptr;
	NativeOutputPosition position;
	if (!nativeOutputHitTestGlobal(QCursor::pos(), view, position, nullptr, nullptr, true))
		return {};

	return wordAtNativeOutputPosition(position);
}

QString WorldView::wordAtNativeOutputPosition(const NativeOutputPosition &position) const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (position.line < 0 || position.line >= lines.size())
		return {};
	const QString text = lines.at(position.line).text;
	if (text.isEmpty())
		return {};

	int  pos = qBound(0, position.column, sizeToInt(text.size()) - 1);

	auto isDelim = [this](QChar ch)
	{ return ch.isSpace() || m_globalViewSettings->wordDelimiters.contains(ch); };

	if (isDelim(text.at(pos)))
	{
		if (pos > 0 && !isDelim(text.at(pos - 1)))
			pos -= 1;
		else
			return {};
	}

	int start = pos;
	while (start > 0 && !isDelim(text.at(start - 1)))
		--start;
	int end = pos;
	while (end < text.size() && !isDelim(text.at(end)))
		++end;

	return text.mid(start, end - start);
}

bool WorldView::nativeOutputWordRange(const NativeOutputPosition &position, NativeOutputPosition &start,
                                      NativeOutputPosition &end) const
{
	start = {};
	end   = {};

	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	if (position.line < 0 || position.line >= lines.size())
		return false;
	const QString &text = lines.at(position.line).text;
	if (text.isEmpty())
		return false;

	const QString &delimiters  = m_globalViewSettings->doubleClickWordDelimiters.isEmpty()
	                                 ? m_globalViewSettings->wordDelimiters
	                                 : m_globalViewSettings->doubleClickWordDelimiters;
	auto           isDelimiter = [&delimiters](const QChar character)
	{ return character.isSpace() || delimiters.contains(character); };

	const int probe = qBound(0, position.column, sizeToInt(text.size()) - 1);
	if (isDelimiter(text.at(probe)))
		return false;

	int startColumn = probe;
	while (startColumn > 0 && !isDelimiter(text.at(startColumn - 1)))
		--startColumn;
	int endColumn = probe;
	while (endColumn < text.size() && !isDelimiter(text.at(endColumn)))
		++endColumn;

	start = {position.line, startColumn};
	end   = {position.line, endColumn};
	return true;
}

void WorldView::setWordDelimiters(const QString &delimiters, const QString &doubleClickDelimiters)
{
	WorldViewGlobalSettings &settings  = ensureLocalGlobalViewSettings();
	settings.wordDelimiters            = delimiters;
	settings.doubleClickWordDelimiters = doubleClickDelimiters;
}

void WorldView::setTabCompletionExcludesSymbolPrefix(const bool enabled)
{
	m_tabCompletionExcludesSymbolPrefix = enabled;
}

void WorldView::setTabCompletionExcludesSymbolSuffix(const bool enabled)
{
	m_tabCompletionExcludesSymbolSuffix = enabled;
}

void WorldView::setSmoothScrolling(bool smooth, bool smoother)
{
	WorldViewGlobalSettings &settings = ensureLocalGlobalViewSettings();
	settings.smoothScrolling          = smooth;
	settings.smootherScrolling        = smoother;
	syncOutputScrollSingleStep();
	const int inputStep = smoother ? 1 : 5;
	if (m_input && m_input->verticalScrollBar())
		m_input->verticalScrollBar()->setSingleStep(inputStep);
}

void WorldView::setBleedBackground(bool enabled)
{
	if (m_globalViewSettings->bleedBackground == enabled)
		return;
	ensureLocalGlobalViewSettings().bleedBackground = enabled;
	if (m_outputStack)
		m_outputStack->update();
	if (m_outputContainer)
		m_outputContainer->update();
}

void WorldView::setSplitViewDividerWidth(const int width)
{
	const int boundedWidth = qBound(kMinimumSplitViewDividerWidth, width, kMaximumSplitViewDividerWidth);
	if (m_splitViewDividerWidth == boundedWidth)
		return;
	m_splitViewDividerWidth = boundedWidth;
	if (m_outputSplitter)
		m_outputSplitter->setHandleWidth(m_scrollbackSplitActive ? m_splitViewDividerWidth : 0);
	if (m_scrollbackSplitActive)
		requestNativeOutputRepaint();
}

void WorldView::setAllTypingToCommandWindow(bool enabled)
{
	ensureLocalGlobalViewSettings().allTypingToCommandWindow = enabled;
}

WorldViewGlobalSettings &WorldView::ensureLocalGlobalViewSettings()
{
	if (m_globalViewSettings != &m_localGlobalViewSettings)
	{
		if (m_globalViewSettings)
			m_localGlobalViewSettings = *m_globalViewSettings;
		m_globalViewSettings = &m_localGlobalViewSettings;
		QObject::disconnect(m_globalViewSettingsConnection);
		m_globalViewSettingsConnection = {};
	}
	return m_localGlobalViewSettings;
}

void WorldView::applySharedGlobalViewSettings()
{
	if (!m_globalViewSettings)
		return;
	const bool scalerPolicyChanged =
	    m_appliedMiniWindowScalerDisabled != m_globalViewSettings->disableMiniWindowScaler;
	m_appliedMiniWindowScalerDisabled = m_globalViewSettings->disableMiniWindowScaler;
	setSplitViewDividerWidth(m_globalViewSettings->splitViewDividerWidth);
	syncOutputScrollSingleStep();
	if (m_input && m_input->verticalScrollBar())
		m_input->verticalScrollBar()->setSingleStep(m_globalViewSettings->smootherScrolling ? 1 : 5);
	if (m_outputStack)
		m_outputStack->update();
	if (m_outputContainer)
		m_outputContainer->update();
	if (scalerPolicyChanged)
		synchronizeMiniWindowLayoutPolicyChange();
}

int WorldView::inputSelectionStartColumn() const
{
	if (!m_input)
		return 0;
	const QTextCursor cursor = m_input->textCursor();
	const int         start  = cursor.selectionStart();
	// Legacy GetInfo(236): return caret/selection start + 1 even when no selection.
	return start + 1;
}

int WorldView::inputSelectionEndColumn() const
{
	if (!m_input)
		return 0;
	const QTextCursor cursor = m_input->textCursor();
	const int         start  = cursor.selectionStart();
	const int         end    = cursor.selectionEnd();
	if (end <= start)
		return 0;
	return end;
}

QPlainTextEdit *WorldView::inputEditor() const
{
	return m_commandInteractionEnabled ? m_input : nullptr;
}

int WorldView::outputSelectionStartLine() const
{
	int startLine   = 0;
	int startColumn = 0;
	int endLine     = 0;
	int endColumn   = 0;
	if (!nativeOutputSelectionBounds(startLine, startColumn, endLine, endColumn))
		return 0;
	return startLine;
}

int WorldView::outputSelectionEndLine() const
{
	int startLine   = 0;
	int startColumn = 0;
	int endLine     = 0;
	int endColumn   = 0;
	if (!nativeOutputSelectionBounds(startLine, startColumn, endLine, endColumn))
		return 0;
	return endLine;
}

int WorldView::outputSelectionStartColumn() const
{
	int startLine   = 0;
	int startColumn = 0;
	int endLine     = 0;
	int endColumn   = 0;
	if (!nativeOutputSelectionBounds(startLine, startColumn, endLine, endColumn))
		return 0;
	return startColumn;
}

int WorldView::outputSelectionEndColumn() const
{
	int startLine   = 0;
	int startColumn = 0;
	int endLine     = 0;
	int endColumn   = 0;
	if (!nativeOutputSelectionBounds(startLine, startColumn, endLine, endColumn))
		return 0;
	return endColumn;
}

int WorldView::outputClientHeight() const
{
	if (m_outputStack)
		return m_outputStack->height();
	if (!m_output)
		return 0;
	return m_output->viewport()->height();
}

int WorldView::outputClientWidth() const
{
	if (m_outputStack)
		return m_outputStack->width();
	if (!m_output)
		return 0;
	return m_output->viewport()->width();
}

QRect WorldView::outputTextRectangle() const
{
	QRect rect = outputTextRectangleUnreserved();
	if (m_runtime && hasConfiguredTextRectangle(m_runtime->textRectangle()))
		return rect;
	if (m_wrapMarginReservationPixels > 0)
		rect.adjust(0, 0, -qMin(m_wrapMarginReservationPixels, qMax(0, rect.width() - 1)), 0);
	return rect;
}

QRect WorldView::outputTextRectangleUnreserved() const
{
	if (!m_outputStack || !m_outputSplitter)
		return {};
	return m_outputSplitter->geometry();
}

QRect WorldView::outputTextViewportRectangle() const
{
	QRect rect = outputTextViewportRectangleUnreserved();
	if (m_runtime && hasConfiguredTextRectangle(m_runtime->textRectangle()))
		return rect;
	if (m_wrapMarginReservationPixels > 0)
		rect.adjust(0, 0, -qMin(m_wrapMarginReservationPixels, qMax(0, rect.width() - 1)), 0);
	return rect;
}

QRect WorldView::outputTextViewportRectangleUnreserved() const
{
	if (!m_outputStack || !m_output || !m_output->viewport())
		return outputTextRectangleUnreserved();
	return {m_output->viewport()->mapTo(m_outputStack, QPoint(0, 0)), m_output->viewport()->size()};
}

QFont WorldView::outputFont() const
{
	if (!m_output)
		return {};
	return m_output->font();
}

QSize WorldView::nawsWindowSize() const
{
	const QRect textRect = outputTextRectangle();
	if (!m_nawsOutputGeometryEstablished || !m_output || textRect.width() <= 0 || textRect.height() <= 0)
		return {};

	const QFontMetrics metrics(m_output->font());
	const int          characterWidth   = qMax(1, metrics.horizontalAdvance(QLatin1Char('x')));
	const qreal        lineAdvance      = nativeRowAdvance(m_output->font(), m_lineSpacing).pixels();
	constexpr int      maximumDimension = std::numeric_limits<quint16>::max();
	const int          columns          = qBound(1, textRect.width() / characterWidth, maximumDimension);
	const int          rows =
	    qBound(1, static_cast<int>(std::floor(textRect.height() / lineAdvance)), maximumDimension);
	return {columns, rows};
}

void WorldView::focusInput() const
{
	if (!m_commandInteractionEnabled || !m_input)
		return;
	m_input->setFocus(Qt::OtherFocusReason);
}

int WorldView::outputScrollPosition() const
{
	if (!m_output)
		return 0;
	const NativeOutputScrollState state = nativeOutputScrollState(m_output);
	return state.valid ? state.value : 0;
}

bool WorldView::outputScrollBarVisible() const
{
	return m_outputScrollBarWanted;
}

bool WorldView::outputScrollBarWanted() const
{
	return m_outputScrollBarWanted;
}

void WorldView::requestInputViewportSync()
{
	if (!m_input || m_inputViewportSyncQueued)
		return;
	m_inputViewportSyncQueued = true;
	QPointer<WorldView> guard(this);
	QMetaObject::invokeMethod(
	    this,
	    [guard]
	    {
		    if (!guard)
			    return;
		    guard->synchronizePendingInputViewportLayout();
	    },
	    Qt::QueuedConnection);
}

void WorldView::synchronizePendingInputViewportLayout()
{
	if (!m_input || !m_inputViewportSyncQueued)
		return;
	m_inputViewportSyncQueued = false;
	updateInputWrap();
	updateInputHeight();
}

void WorldView::requestDrawOutputWindowNotification(const bool preserveDuringCallbackSuppression)
{
	if (!m_commandInteractionEnabled || !m_runtime)
	{
		m_drawViewportNotificationPending = false;
		return;
	}
	if (m_drawCallbackOutputPresentationSuppressed &&
	    (m_drawOutputWindowCallbackActive || m_runtimeOutputMutationBatchSuppressesDrawNotifications))
	{
		if (preserveDuringCallbackSuppression)
		{
			m_drawViewportNotificationPending = true;
			if (m_runtime)
				m_runtime->recordIncomingPresentationRequests(false, false, true);
		}
		return;
	}
	if (m_drawNotifyQueued)
	{
		if (hasPendingOutputPresentationWork())
		{
			m_drawViewportNotificationPending = true;
			if (m_runtime)
				m_runtime->recordIncomingPresentationRequests(false, false, true);
		}
		return;
	}
	m_drawViewportNotificationPending = true;
	if (m_runtime)
		m_runtime->recordIncomingPresentationRequests(false, false, true);
	schedulePendingDrawOutputWindowNotification();
}

void WorldView::schedulePendingDrawOutputWindowNotification()
{
	if (!m_drawViewportNotificationPending || m_drawNotifyQueued || m_drawOutputWindowCallbackActive ||
	    m_drawCallbackOutputPresentationSuppressed || hasPendingOutputPresentationWork())
	{
		return;
	}
	m_drawNotifyQueued              = true;
	const quint64 bindingGeneration = m_drawNotificationBindingGeneration;
	QMetaObject::invokeMethod(
	    this,
	    [this, bindingGeneration]
	    {
		    if (bindingGeneration != m_drawNotificationBindingGeneration)
			    return;
		    m_drawNotifyQueued = false;
		    dispatchPendingDrawOutputWindowNotification();
	    },
	    Qt::QueuedConnection);
}

void WorldView::dispatchPendingDrawOutputWindowNotification()
{
	if (!m_drawViewportNotificationPending || m_drawNotifyQueued || m_drawOutputWindowCallbackActive ||
	    m_drawCallbackOutputPresentationSuppressed || hasPendingOutputPresentationWork())
	{
		return;
	}
	m_drawViewportNotificationPending = false;
	m_presentedIncomingDrawRevision   = m_eligibleIncomingDrawRevision;
	notifyDrawOutputWindow();
}

void WorldView::setDrawOutputWindowCallbackActive(const bool active)
{
	m_drawOutputWindowCallbackActive = m_commandInteractionEnabled && active;
	if (!m_drawOutputWindowCallbackActive)
	{
		replayPendingDrawOutputWindowNotification();
		releaseSemanticOutputRepaint();
	}
}

void WorldView::resetDrawOutputWindowNotificationState()
{
	++m_drawNotificationBindingGeneration;
	m_drawNotifyQueued                                      = false;
	m_drawOutputWindowCallbackActive                        = false;
	m_drawCallbackOutputPresentationSuppressed              = false;
	m_drawViewportNotificationPending                       = false;
	m_runtimeOutputMutationBatchSuppressesDrawNotifications = false;
	m_drawCallbackCompletionsPending                        = 0;
	++m_drawPresentationSuppressionGeneration;
	releaseSemanticOutputRepaint();
}

void WorldView::replayPendingDrawOutputWindowNotification()
{
	schedulePendingDrawOutputWindowNotification();
}

void WorldView::requestWorldOutputResizedNotification()
{
	if (!m_commandInteractionEnabled || !m_runtime)
		return;
	const QSize clientSize(outputClientWidth(), outputClientHeight());
	if (clientSize.width() <= 0 || clientSize.height() <= 0)
		return;
	if (m_lastQueuedOutputClientSizeValid && clientSize == m_lastQueuedOutputClientSize)
		return;
	m_lastQueuedOutputClientSize      = clientSize;
	m_lastQueuedOutputClientSizeValid = true;
	if (m_worldOutputResizedQueued)
		return;
	m_worldOutputResizedQueued = true;
	QMetaObject::invokeMethod(
	    this,
	    [this]
	    {
		    m_worldOutputResizedQueued = false;
		    if (m_runtime)
			    m_runtime->notifyWorldOutputResized();
	    },
	    Qt::QueuedConnection);
}

void WorldView::notifyDrawOutputWindow()
{
	if (!m_commandInteractionEnabled || !m_runtime)
	{
		releaseSemanticOutputRepaint();
		return;
	}
	const int fontHeight     = m_runtime->outputFontHeight();
	const int adjustedScroll = outputScrollPosition() - m_inputPixelOffset;
	int       firstLine      = 1;
	if (fontHeight > 0)
	{
		firstLine = (adjustedScroll / fontHeight) + 1;
		if (firstLine < 1)
			firstLine = 1;
	}
	++m_drawCallbackCompletionsPending;
	const quint64       bindingGeneration = m_drawNotificationBindingGeneration;
	QPointer<WorldView> guard(this);
	m_runtime->notifyDrawOutputWindow(firstLine, adjustedScroll,
	                                  [guard, bindingGeneration]
	                                  {
		                                  if (!guard ||
										      bindingGeneration != guard->m_drawNotificationBindingGeneration)
			                                  return;
		                                  if (guard->m_drawCallbackCompletionsPending > 0)
			                                  --guard->m_drawCallbackCompletionsPending;
		                                  guard->releaseSemanticOutputRepaint();
	                                  });
}

void WorldView::copySelection() const
{
	QString outputText;
	const_cast<WorldView *>(this)->withCallbackOutputProjection(
	    [this, &outputText](const NativeOutputRenderLines &) { outputText = nativeOutputSelectionText(); });
	if (!outputText.isEmpty())
	{
		QGuiApplication::clipboard()->setText(outputText);
		return;
	}

	if (hasInputSelection())
	{
		const QTextCursor inputCursor = m_input->textCursor();
		QString           text        = inputCursor.selectedText();
		text.replace(QChar(0x2029), QLatin1Char('\n'));
		QGuiApplication::clipboard()->setText(text);
	}
}

QString WorldView::outputSelectionText() const
{
	return nativeOutputSelectionText();
}

QString WorldView::inputSelectionText() const
{
	if (!hasInputSelection())
		return {};
	const QTextCursor cursor = m_input->textCursor();
	QString           text   = cursor.selectedText();
	text.replace(QChar(0x2029), QLatin1Char('\n'));
	return text;
}

QString WorldView::outputPlainText() const
{
	const NativeOutputRenderLines &lines = nativeOutputRenderLines();
	QStringList                    joined;
	joined.reserve(lines.size());
	for (const NativeOutputRenderLine &line : lines)
		joined.push_back(line.text);
	return joined.join(QLatin1Char('\n'));
}

QString WorldView::outputSelectedText() const
{
	return nativeOutputSelectionText();
}

void WorldView::copySelectionAsHtml() const
{
	QString html;
	const_cast<WorldView *>(this)->withCallbackOutputProjection(
	    [this, &html](const NativeOutputRenderLines &) { html = nativeOutputSelectionClipboardHtml(); });
	if (html.isEmpty())
		return;
	auto data = std::make_unique<QMimeData>();
	data->setHtml(html);
	data->setText(html);
	QGuiApplication::clipboard()->setMimeData(data.release());
}

QString WorldView::nativeOutputSelectionClipboardHtml() const
{
	QString text = nativeOutputSelectionText();
	if (text.isEmpty())
		return {};
	QString bodyContent = nativeOutputSelectionHtml();
	if (bodyContent.isEmpty())
		bodyContent = text.toHtmlEscaped();
	const WrapTextBrowser *source =
	    m_nativeOutputSelection.sourceView ? m_nativeOutputSelection.sourceView : m_output;
	if (!source)
		source = m_output;
	if (!source)
		return {};

	const QFont   font     = source->font();
	const QString fontFace = font.family();
	const QColor  back     = source->palette().color(QPalette::Base);

	QString       html;
	html += QStringLiteral("<!-- Produced by QMud v %1 - qmud.dev -->\n")
	            .arg(QString::fromLatin1(kVersionString));
	html += QStringLiteral("<table border=0 cellpadding=5 bgcolor=\"#%1%2%3\">\n")
	            .arg(back.red(), 2, 16, QLatin1Char('0'))
	            .arg(back.green(), 2, 16, QLatin1Char('0'))
	            .arg(back.blue(), 2, 16, QLatin1Char('0'));
	html += QStringLiteral("<tr><td>\n");
	html += QStringLiteral(
	            "<pre><code>"
	            "<font size=2 face=\"%1, DejaVu Sans Mono, Consolas, Menlo, Monaco, Courier New, Courier\">"
	            "<font color=\"#0\">")
	            .arg(fontFace.toHtmlEscaped());
	html += bodyContent;
	html += QStringLiteral("</font></font></code></pre>\n");
	html += QStringLiteral("</td></tr></table>\n");

	return html;
}

void WorldView::appendStandaloneOutputEntry(const QString                          &text,
                                            const QVector<WorldRuntime::StyleSpan> &spans,
                                            const bool hardReturn, const int flags, const QDateTime &time)
{
	WorldRuntime::LineEntry entry;
	entry.text       = text;
	entry.flags      = flags;
	entry.spans      = spans;
	entry.hardReturn = hardReturn;
	entry.time       = time.toUTC();
	if (m_nativeStandaloneNextLineNumber <= 0)
		m_nativeStandaloneNextLineNumber = 1;
	entry.lineNumber = m_nativeStandaloneNextLineNumber++;
	m_nativeStandaloneOutputLines.push_back(entry);
	m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::Standalone;
	m_nativeRenderModel->m_nativeRenderLineCacheValid  = false;
}

void WorldView::appendOutputTextInternal(const QString &text, bool newLine, bool recordLine, int flags,
                                         const QVector<WorldRuntime::StyleSpan> &spans)
{
	if (m_runtime && !m_commandInteractionEnabled)
		return;

	if (recordLine && m_runtime && (flags & WorldRuntime::LineHorizontalRule) != 0)
		m_runtime->finalizeOpenOutputLineHardReturn();

	const bool shouldBreakAfterInlineInput =
	    (flags & (WorldRuntime::LineOutput | WorldRuntime::LineNote)) != 0;
	bool injectPendingBreakBeforeRender = false;
	if (shouldBreakAfterInlineInput && m_breakBeforeNextServerOutput)
	{
		// If this call already hard-breaks (e.g. Note()), just consume the
		// pending break flag. Otherwise, inject a line break first.
		if (!(text.isEmpty() && newLine))
		{
			if (m_runtime)
				m_runtime->finalizePendingInputLineHardReturn();
			injectPendingBreakBeforeRender = true;
		}
		else
			m_breakBeforeNextServerOutput = false;
		if (injectPendingBreakBeforeRender)
			m_breakBeforeNextServerOutput = false;
	}

	int recordedFlags = flags;
	if (m_runtime)
	{
		const QMap<QString, QString> &attrs   = m_runtime->worldAttributes();
		auto                          enabled = [](const QString &value)
		{
			return value == QStringLiteral("1") ||
			       value.compare(QStringLiteral("y"), Qt::CaseInsensitive) == 0 ||
			       value.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
		};
		const bool logOutput = enabled(attrs.value(QStringLiteral("log_output")));
		const bool logInput  = enabled(attrs.value(QStringLiteral("log_input")));
		const bool logNotes  = enabled(attrs.value(QStringLiteral("log_notes")));
		bool       shouldLog = false;
		if (flags & WorldRuntime::LineNote)
			shouldLog = logNotes;
		else if (flags & WorldRuntime::LineInput)
			shouldLog = logInput;
		else if (flags & WorldRuntime::LineOutput)
			shouldLog = logOutput;
		if (shouldLog)
			recordedFlags |= WorldRuntime::LineLog;
	}

	QVector<WorldRuntime::StyleSpan> displaySpans = spans;
	if (displaySpans.isEmpty() && !text.isEmpty())
	{
		WorldRuntime::StyleSpan span;
		span.length = sizeToInt(text.size());
		QColor fore;
		QColor back;
		outputDefaultSpanColours(fore, back);
		span.fore = fore;
		span.back = back;
		displaySpans.push_back(span);
	}

	WorldRuntime::LineEntry displayEntry;
	displayEntry.text  = text;
	displayEntry.flags = recordedFlags;
	displayEntry.spans = displaySpans;
	displayEntry.time  = QDateTime::currentDateTimeUtc();
	QDateTime previousLineTime;

	if (recordLine && m_runtime)
	{
		if (displaySpans.isEmpty())
			m_runtime->addLine(text, recordedFlags, newLine);
		else
			m_runtime->addLine(text, recordedFlags, displaySpans, newLine);
		return;
	}

	if (m_frozen)
	{
		if (!m_flushingPending)
		{
			PendingOutput pending;
			pending.text                    = displayEntry.text;
			pending.newLine                 = newLine;
			pending.flags                   = displayEntry.flags;
			pending.spans                   = displayEntry.spans;
			pending.injectBreakBeforeRender = injectPendingBreakBeforeRender;
			m_pendingOutput.push_back(pending);
		}
		return;
	}

	QString                          displayText   = displayEntry.text;
	QVector<WorldRuntime::StyleSpan> renderedSpans = displayEntry.spans;
	buildDisplayLine(displayEntry, previousLineTime, displayText, renderedSpans);

	if (injectPendingBreakBeforeRender)
		appendStandaloneOutputEntry(QString(), {}, true, WorldRuntime::LineOutput, displayEntry.time);
	appendStandaloneOutputEntry(displayText, renderedSpans, newLine, displayEntry.flags, displayEntry.time);
	m_accessibleOutputPendingTailAppend = true;
	syncOutputTextVisibilityForNativeCanvas();
	requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
	requestSemanticOutputRepaint(SemanticOutputRepaint::Tail);
}

void WorldView::updatePartialOutputText(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans)
{
	quint64 partialLineRevision = m_nativeRenderModel->m_nativePartialOutputRevision;
	if (!m_nativeRenderModel->m_nativeHasPartialOutput)
	{
		partialLineRevision = m_nextLocalPartialOutputRevision++;
		if (m_nextLocalPartialOutputRevision == 0)
			m_nextLocalPartialOutputRevision = 1;
	}
	updateRuntimePartialOutputText(text, spans, partialLineRevision);
}

void WorldView::updateRuntimePartialOutputText(const QString                          &text,
                                               const QVector<WorldRuntime::StyleSpan> &spans,
                                               const quint64                           partialLineRevision)
{
	if (text.isEmpty())
	{
		m_accessibleOutputLastAnnouncedPartialText.clear();
		clearPartialOutput();
		return;
	}
	m_runtimeBatchPartialClearPending = false;

	m_hasPartialOutput    = false;
	m_partialOutputStart  = 0;
	m_partialOutputLength = 0;
	if (m_breakBeforeNextServerOutput && !text.isEmpty())
		commitPendingInlineInputBreak();

	QVector<WorldRuntime::StyleSpan> partialSpans;
	if (spans.isEmpty())
	{
		WorldRuntime::StyleSpan span;
		span.length = sizeToInt(text.size());
		QColor fore;
		QColor back;
		outputDefaultSpanColours(fore, back);
		span.fore = fore;
		span.back = back;
		partialSpans.push_back(span);
	}
	else
	{
		partialSpans.reserve(spans.size());
		for (const WorldRuntime::StyleSpan &span : spans)
		{
			if (span.length <= 0)
				continue;
			partialSpans.push_back(span);
		}
	}
	if (m_nativeRenderModel->m_lastCompletedPartialRuntimeLineNumber > 0 &&
	    m_nativeRenderModel->m_lastCompletedPartialRevision != partialLineRevision)
	{
		m_nativeRenderModel->m_lastCompletedPartialRevision          = 0;
		m_nativeRenderModel->m_lastCompletedPartialRuntimeLineNumber = 0;
	}

	if (m_nativeRenderModel->m_nativeHasPartialOutput &&
	    m_nativeRenderModel->m_nativePartialOutputRevision == partialLineRevision &&
	    m_nativeRenderModel->m_nativePartialOutputText == text &&
	    styleSpanVectorsEquivalent(m_nativeRenderModel->m_nativePartialOutputSpans, partialSpans))
	{
		m_accessibleOutputPendingTailAppend = true;
		syncOutputTextVisibilityForNativeCanvas();
		requestNativeRuntimeOutputPresentationSync(false, true);
		return;
	}

	if (m_nativeRenderModel->m_nativePartialOutputRevision != partialLineRevision)
		m_nativeRenderModel->m_nativePartialReservedLineNumber = 0;
	m_nativeRenderModel->m_nativeHasPartialOutput      = true;
	m_nativeRenderModel->m_nativePartialOutputText     = text;
	m_nativeRenderModel->m_nativePartialOutputSpans    = std::move(partialSpans);
	m_nativeRenderModel->m_nativePartialOutputRevision = partialLineRevision;
	m_accessibleOutputPendingTailAppend                = true;
	syncOutputTextVisibilityForNativeCanvas();
	requestNativeRuntimeOutputPresentationSync(false, true);
}

void WorldView::clearPartialOutput()
{
	m_nativeRenderModel->m_nativeHasPartialOutput = false;
	m_nativeRenderModel->m_nativePartialOutputText.clear();
	m_nativeRenderModel->m_nativePartialOutputSpans.clear();
	m_nativeRenderModel->m_nativePartialOutputRevision     = 0;
	m_nativeRenderModel->m_nativePartialReservedLineNumber = 0;
	if (m_runtimeOutputMutationBatchDepth > 0)
	{
		m_runtimeBatchPartialClearPending = true;
		requestDrawOutputWindowNotification();
		return;
	}

	if (!m_nativeRenderModel->m_nativePartialRenderLineApplied && !m_hasPartialOutput &&
	    m_partialOutputStart == 0 && m_partialOutputLength == 0)
	{
		requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
		return;
	}

	removeNativePartialRenderLineOverlay();
	m_hasPartialOutput    = false;
	m_partialOutputStart  = 0;
	m_partialOutputLength = 0;
	syncOutputTextVisibilityForNativeCanvas();
	m_accessibleOutputPendingTailAppend = false;
	requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
}

void WorldView::completePartialOutputAsRuntimeLine(const quint64 partialLineRevision,
                                                   const qint64  runtimeLineNumber)
{
	if (runtimeLineNumber > 0 &&
	    (m_nativeRenderModel->m_nativePartialRenderLineSourceRevision == partialLineRevision ||
	     m_nativeRenderModel->m_lastCompletedPartialRevision == partialLineRevision))
	{
		m_nativeRenderModel->m_lastCompletedPartialRevision          = partialLineRevision;
		m_nativeRenderModel->m_lastCompletedPartialRuntimeLineNumber = runtimeLineNumber;
		if (m_runtimeOutputMutationBatchDepth > 0)
		{
			m_runtimeBatchHasCompletedPartial        = true;
			m_runtimeBatchCompletedPartialRevision   = partialLineRevision;
			m_runtimeBatchCompletedPartialLineNumber = runtimeLineNumber;
		}
		else
		{
			rebindNativePartialOutputAnchors(partialLineRevision, runtimeLineNumber);
		}
	}
	clearPartialOutput();
}

void WorldView::reservePartialOutputAsRuntimeLine(const quint64 partialLineRevision,
                                                  const qint64  runtimeLineNumber) const
{
	rebindNativePartialOutputAnchors(partialLineRevision, runtimeLineNumber);
}

void WorldView::rebindNativePartialOutputAnchors(const quint64 partialLineRevision,
                                                 const qint64  runtimeLineNumber) const
{
	if (runtimeLineNumber <= 0)
		return;

	if (m_nativeRenderModel->m_nativeHasPartialOutput &&
	    m_nativeRenderModel->m_nativePartialOutputRevision == partialLineRevision)
	{
		m_nativeRenderModel->m_nativePartialReservedLineNumber = runtimeLineNumber;
	}
	if (m_outputKeyboardReview &&
	    m_outputKeyboardReview->source.kind == NativeOutputSourceFragmentKind::PartialOutput &&
	    m_outputKeyboardReview->source.partialRevision == partialLineRevision)
	{
		// The review source stays on the partial line until the renderer publishes this runtime line.
		m_outputKeyboardReview->source.lineNumber = runtimeLineNumber;
	}

	auto rebind = [partialLineRevision, runtimeLineNumber](NativeOutputSourceAnchor &anchor)
	{
		if (!anchor.valid || anchor.kind != NativeOutputSourceFragmentKind::PartialOutput ||
		    anchor.partialRevision != partialLineRevision)
		{
			return;
		}
		anchor.kind            = NativeOutputSourceFragmentKind::RuntimeLine;
		anchor.lineNumber      = runtimeLineNumber;
		anchor.partialRevision = 0;
	};
	rebind(m_nativeOutputSelection.anchorSource);
	rebind(m_nativeOutputSelection.cursorSource);
	if (m_outputFind)
	{
		rebind(m_outputFind->startSourcePosition);
		rebind(m_outputFind->endSourcePosition);
	}
}

void WorldView::beginRuntimeOutputMutationBatch(const bool suppressDrawNotifications)
{
	if (m_runtimeOutputMutationBatchDepth == 0 && m_nativeRuntimeOutputPresentationQueued)
		materializeCompletedOutputPresentation();

	if (m_runtimeOutputMutationBatchDepth == 0)
		m_runtimeOutputMutationBatchSuppressesDrawNotifications = suppressDrawNotifications;
	else if (suppressDrawNotifications)
		m_runtimeOutputMutationBatchSuppressesDrawNotifications = true;
	if (suppressDrawNotifications)
	{
		m_drawCallbackOutputPresentationSuppressed = true;
		++m_drawPresentationSuppressionGeneration;
	}
	++m_runtimeOutputMutationBatchDepth;
}

void WorldView::endRuntimeOutputMutationBatch()
{
	if (m_runtimeOutputMutationBatchDepth <= 0)
		return;
	--m_runtimeOutputMutationBatchDepth;
	if (m_runtimeOutputMutationBatchDepth > 0)
		return;
	m_runtimeOutputMutationBatchSuppressesDrawNotifications = false;
	queueSemanticOutputRepaint(std::exchange(m_batchedSemanticOutputRepaint, SemanticOutputRepaint::None));
	const bool presentationSyncDeferred =
	    std::exchange(m_nativeRuntimeOutputPresentationDeferredUntilBatchEnd, false);
	const bool    hasCompletedPartial = std::exchange(m_runtimeBatchHasCompletedPartial, false);
	const quint64 completedPartialRevision =
	    std::exchange(m_runtimeBatchCompletedPartialRevision, quint64{0});
	const qint64 completedPartialLineNumber =
	    std::exchange(m_runtimeBatchCompletedPartialLineNumber, qint64{0});
	if (hasCompletedPartial && completedPartialLineNumber > 0)
		rebindNativePartialOutputAnchors(completedPartialRevision, completedPartialLineNumber);
	if (m_runtimeOutputMutationBatchNeedsRebuild)
	{
		m_runtimeOutputMutationBatchNeedsRebuild = false;
		if (m_runtime)
			restoreOutputFromPersistedLines(m_runtime->lines());
	}
	if (m_runtimeBatchPartialClearPending)
	{
		m_runtimeBatchPartialClearPending = false;
		clearPartialOutput();
	}
	if (presentationSyncDeferred)
	{
		materializeCompletedOutputPresentation();
		scheduleNativeRuntimeOutputPresentationSync(true);
	}
	if (!m_drawCallbackOutputPresentationSuppressed)
		return;

	const quint64       suppressionGeneration = m_drawPresentationSuppressionGeneration;
	const quint64       bindingGeneration     = m_drawNotificationBindingGeneration;
	QPointer<WorldView> guard(this);
	QMetaObject::invokeMethod(
	    this,
	    [guard, suppressionGeneration, bindingGeneration]
	    {
		    if (!guard || bindingGeneration != guard->m_drawNotificationBindingGeneration ||
			    suppressionGeneration != guard->m_drawPresentationSuppressionGeneration)
		    {
			    return;
		    }
		    guard->m_drawCallbackOutputPresentationSuppressed = false;
		    guard->replayPendingDrawOutputWindowNotification();
		    guard->releaseSemanticOutputRepaint();
	    },
	    Qt::QueuedConnection);
}

bool WorldView::commitPendingIncomingPartialOutput() const
{
	if (!m_runtime)
		return false;
	const QPointer<WorldRuntime> runtime(m_runtime);
	runtime->beginOutputViewMutationBatch();
	[[maybe_unused]] const auto finishMutationBatch = qScopeGuard(
	    [runtime]
	    {
		    if (runtime)
			    runtime->endOutputViewMutationBatch();
	    });
	QString completedLine;
	qint64  completedLineNumber          = 0;
	quint64 completedPartialLineRevision = 0;
	if (!runtime->commitPendingIncomingPartialLineStorage(&completedLine, &completedLineNumber,
	                                                      &completedPartialLineRevision))
		return false;
	runtime->completePartialOutputPresentation(completedPartialLineRevision, completedLineNumber);
	if (runtime)
		runtime->firePluginScreendraw(0, 0, completedLine);
	return true;
}

void WorldView::applyOutputPresentationMutation(const WorldRuntime::OutputPresentationMutation &mutation)
{
	using Kind = WorldRuntime::OutputPresentationMutation::Kind;
	if (m_runtimeOutputMutationBatchNeedsRebuild && m_runtimeOutputMutationBatchDepth > 0 &&
	    mutation.kind != Kind::Clear)
	{
		return;
	}
	if (mutation.sequence != 0 && m_nativeRenderModel->lastOutputMutationSequence >= mutation.sequence)
	{
		if (mutation.kind == Kind::Rebuild && m_runtime)
		{
			restoreOutputFromPersistedLines(m_runtime->lines());
			return;
		}
		const bool followTail =
		    mutation.kind == Kind::LinesAppended || mutation.kind == Kind::RangeChangedAndLinesAppended;
		if (followTail)
		{
			m_accessibleOutputPendingTailAppend = true;
			syncOutputTextVisibilityForNativeCanvas();
		}
		if (mutation.kind == Kind::Clear)
		{
			m_outputKeyboardReview.reset();
			invalidateOutputFindCursor();
			clearNativeOutputSelection(true);
			if (m_runtimeOutputMutationBatchDepth > 0)
			{
				requestNativeRuntimeOutputPresentationSync(false, false);
			}
			else if (m_nativeConsumedRenderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
			{
				static_cast<void>(synchronizeNativeRuntimeOutputPresentation(false, false));
			}
			requestSemanticOutputRepaint(SemanticOutputRepaint::Full);
			return;
		}
		if (m_runtimeOutputMutationBatchDepth == 0 &&
		    m_nativeConsumedRenderRevision != m_nativeRenderModel->m_nativeRenderLineCacheRevision)
		{
			static_cast<void>(synchronizeNativeRuntimeOutputPresentation(false, followTail && !m_frozen));
		}
		requestNativeRuntimeOutputPresentationSync(false, followTail && !m_frozen);
		return;
	}
	if (mutation.sequence != 0)
		m_nativeRenderModel->lastOutputMutationSequence = mutation.sequence;
	if (mutation.kind == Kind::LineChanged || mutation.kind == Kind::RangeChanged ||
	    mutation.kind == Kind::LinesAppended || mutation.kind == Kind::RangeChangedAndLinesAppended)
	{
		invalidateCallbackOutputSelectionPresentation();
	}
	switch (mutation.kind)
	{
	case Kind::LineChanged:
		if (mutation.firstChangedIndex >= 0)
			notifyRuntimeOutputLineChanged(mutation.firstChangedIndex);
		else
			notifyRuntimeOutputLineChanged();
		break;
	case Kind::RangeChanged:
		notifyRuntimeOutputRangeChanged(mutation.firstChangedIndex, mutation.lastChangedIndexExclusive,
		                                mutation.structuralEdits(), mutation.removedHeadCount);
		break;
	case Kind::LinesAppended:
		notifyRuntimeOutputLineAppended(mutation.firstAppendedIndex, mutation.lastAppendedIndexExclusive,
		                                mutation.structuralEdits(), mutation.removedHeadCount);
		break;
	case Kind::RangeChangedAndLinesAppended:
		notifyRuntimeOutputRangeChanged(mutation.firstChangedIndex, mutation.lastChangedIndexExclusive,
		                                mutation.structuralEdits(), mutation.removedHeadCount);
		notifyRuntimeOutputLineAppended(mutation.firstAppendedIndex, mutation.lastAppendedIndexExclusive);
		break;
	case Kind::Rebuild:
		if (m_runtime)
			restoreOutputFromPersistedLines(m_runtime->lines());
		break;
	case Kind::Clear:
		clearOutputBuffer();
		break;
	}
}

void WorldView::invalidateCallbackOutputSelectionPresentation()
{
	if (!hasActiveCallbackOutputSelection())
		return;
	emit callbackCommandUiPresentationChanged();
}

bool WorldView::hasActiveCallbackOutputSelection() const
{
	return m_commandInteractionEnabled &&
	       (m_hasOutputSelection || m_nativeOutputSelection.hasSelection || m_nativeOutputSelection.dragging);
}

void WorldView::materializeCompletedOutputPresentation()
{
	if (m_outputProjectionActive || m_materializingOutputPresentation)
		return;
	QScopedValueRollback materializing(m_materializingOutputPresentation, true);
	static_cast<void>(nativeOutputRenderLines());
}

void WorldView::withCallbackOutputProjection(
    const std::function<void(const NativeOutputRenderLines &)> &query)
{
	if (m_outputProjectionActive || m_runtimeOutputMutationBatchDepth == 0)
	{
		query(nativeOutputRenderLines());
		return;
	}
	if (m_runtime)
		m_runtime->flushOutputViewMutationBatch();
	const auto completed               = m_nativeRenderModel;
	auto       projected               = std::make_shared<WorldOutputRenderModel>(*completed);
	projected->m_nativeRenderLineCache = completed->m_nativeRenderLineCache.project();
	projected->m_nativePendingRenderTextEdits.clear();
	if (m_runtimeOutputMutationBatchNeedsRebuild)
		projected->m_nativeRenderLineCacheValid = false;
	NativeOutputProjectionState projectionState;
	projectionState.selection = m_nativeOutputSelection;
	projectionState.followsCompletedDeltas =
	    !projectionState.selection.usesPendingOutputCoordinates &&
	    projectionState.selection.renderRevision == completed->m_nativeRenderLineCacheRevision;
	if (!projectionState.followsCompletedDeltas)
	{
		projectionState.selection.anchorSourceResolutionPending = true;
		projectionState.selection.cursorSourceResolutionPending = true;
	}
	m_nativeRenderModel      = std::move(projected);
	m_outputProjectionState  = &projectionState;
	m_outputProjectionActive = true;
	const auto restore       = qScopeGuard(
	    [this, completed]
	    {
		    m_nativeRenderModel      = completed;
		    m_outputProjectionState  = nullptr;
		    m_outputProjectionActive = false;
	    });
	query(nativeOutputRenderLines(true));
}

std::array<int, 4> WorldView::callbackOutputSelectionBounds()
{
	std::array<int, 4> bounds{};
	if (!hasActiveCallbackOutputSelection())
		return bounds;
	withCallbackOutputProjection(
	    [this, &bounds](const NativeOutputRenderLines &lines)
	    {
		    NativeOutputSelectionState selection;
		    if (resolveNativeOutputSelectionStateForLines(lines, selection) ==
			    NativeOutputSelectionResolveResult::MappedSelection)
			    bounds = {selection.start.line + 1, selection.start.column + 1, selection.end.line + 1,
				          selection.end.column + 1};
	    });
	return bounds;
}

void WorldView::notifyRuntimeOutputLineChanged()
{
	prepareRuntimeOutputMutationPresentation(runtimeOutputTailAdvanced());
	requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
	requestSemanticOutputRepaint(SemanticOutputRepaint::Full);
}

void WorldView::notifyRuntimeOutputLineChanged(const int runtimeLineIndex)
{
	const bool tailAdvanced = runtimeOutputTailAdvanced();
	prepareRuntimeOutputMutationPresentation(tailAdvanced);
	markNativeRuntimeLineRestitchPending(runtimeLineIndex);
	requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
}

void WorldView::notifyRuntimeOutputLineAppended(
    const int firstAppendedIndex, const int lastAppendedIndexExclusive,
    const std::span<const WorldRuntime::OutputBufferEdit> structuralEdits, const int removedHeadCount)
{
	prepareRuntimeOutputMutationPresentation(true);
	transformPendingNativeRuntimeRestitches(structuralEdits);
	const bool exactAppendRange = firstAppendedIndex >= 0 && lastAppendedIndexExclusive > firstAppendedIndex;
	if (!m_nativeRenderModel->m_nativeRuntimeAppendPending)
	{
		m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex = exactAppendRange ? firstAppendedIndex : 0;
		m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive =
		    exactAppendRange ? lastAppendedIndexExclusive : -1;
	}
	else if (exactAppendRange && m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive >=
	                                 m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex)
	{
		m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex =
		    qMin(m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex, firstAppendedIndex);
		m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive =
		    qMax(m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive, lastAppendedIndexExclusive);
	}
	m_nativeRenderModel->m_nativeRuntimeAppendPending           = true;
	m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending = static_cast<int>(
	    qMin<qint64>(std::numeric_limits<int>::max(),
		             static_cast<qint64>(m_nativeRenderModel->m_nativeRuntimeRemovedHeadCountPending) +
		                 qMax(0, removedHeadCount)));
	requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
}

void WorldView::notifyRuntimeOutputRangeChanged(
    const int runtimeLineIndex, const int runtimeLineEndExclusive,
    const std::span<const WorldRuntime::OutputBufferEdit> structuralEdits, const int removedHeadCount)
{
	const bool tailAdvanced = runtimeOutputTailAdvanced();
	prepareRuntimeOutputMutationPresentation(tailAdvanced);
	markNativeRuntimeRangeRestitchPending(runtimeLineIndex, runtimeLineEndExclusive, structuralEdits,
	                                      removedHeadCount);
	requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
}

void WorldView::clearOutputBuffer()
{
	if (m_runtimeOutputMutationBatchDepth > 0)
		m_runtimeOutputMutationBatchNeedsRebuild = true;
	m_outputKeyboardReview.reset();
	invalidateOutputFindCursor();
	stopIncrementalHyperlinkRestyle();
	m_pendingOutput.clear();
	m_hasPartialOutput                            = false;
	m_partialOutputStart                          = 0;
	m_partialOutputLength                         = 0;
	m_nativeRenderModel->m_nativeHasPartialOutput = false;
	m_nativeRenderModel->m_nativePartialOutputText.clear();
	m_nativeRenderModel->m_nativePartialOutputSpans.clear();
	m_nativeRenderModel->m_nativePartialOutputRevision           = 0;
	m_nativeRenderModel->m_nativePartialReservedLineNumber       = 0;
	m_nativeRenderModel->m_lastCompletedPartialRevision          = 0;
	m_nativeRenderModel->m_lastCompletedPartialRuntimeLineNumber = 0;
	if (m_runtime)
	{
		m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::RuntimeLive;
		m_nativeRenderModel->m_nativeRenderLineCacheValid  = false;
		m_accessibleOutputPendingTailAppend                = false;
		m_accessibleOutputLastAnnouncedPartialText.clear();
	}
	else
	{
		m_nativeStandaloneOutputLines.clear();
		m_nativeStandaloneNextLineNumber                   = 1;
		m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::Standalone;
		m_nativeRenderModel->m_nativeRenderLineCacheValid  = false;
		m_accessibleOutputPendingTailAppend                = false;
		m_accessibleOutputLastAnnouncedPartialText.clear();
	}
	clearNativeOutputSelection(true);
	if (m_runtimeOutputMutationBatchDepth > 0)
	{
		requestSemanticOutputRepaint(SemanticOutputRepaint::Full);
		return;
	}
	syncNativeOutputScrollBarsFromLayout(nativeOutputRenderLines());
	syncOutputTextVisibilityForNativeCanvas();
	notifyAccessibleOutputPresented(nativeOutputRenderLines());

	if (m_commandInteractionEnabled)
	{
		if (m_scrollbackSplitActive)
			scrollViewToEnd(m_liveOutput);
		else
			scrollViewToEnd(m_output);
	}
	requestSemanticOutputRepaint(SemanticOutputRepaint::Full);
}

void WorldView::restoreOutputFromPersistedLines(const IndexedRingBuffer<WorldRuntime::LineEntry> &lines)
{
	if (m_runtimeOutputMutationBatchDepth > 0)
	{
		m_runtimeOutputMutationBatchNeedsRebuild = true;
		return;
	}
	const bool retainSharedPartial =
	    m_runtime && m_nativeRenderModel->m_nativeHasPartialOutput &&
	    m_nativeRenderModel->m_nativePartialOutputText == m_runtime->partialOutputPresentationText();
	stopIncrementalHyperlinkRestyle();
	m_pendingOutput.clear();
	m_hasPartialOutput    = false;
	m_partialOutputStart  = 0;
	m_partialOutputLength = 0;
	if (!retainSharedPartial)
	{
		m_nativeRenderModel->m_nativeHasPartialOutput = false;
		m_nativeRenderModel->m_nativePartialOutputText.clear();
		m_nativeRenderModel->m_nativePartialOutputSpans.clear();
		m_nativeRenderModel->m_nativePartialOutputRevision     = 0;
		m_nativeRenderModel->m_nativePartialReservedLineNumber = 0;
	}

	m_accessibleOutputPendingTailAppend = false;
	m_accessibleOutputLastAnnouncedPartialText.clear();
	if (m_runtime)
	{
		if (m_commandInteractionEnabled || !m_nativeRenderModel->m_nativeRenderLineCacheValid)
			rebuildNativeRenderCacheFromLineEntries(m_runtime->lines(), true);
		else
			static_cast<void>(nativeOutputRenderLines());
	}
	else
	{
		m_nativeStandaloneOutputLines = lines;
		qint64 maxLineNumber          = 0;
		for (const WorldRuntime::LineEntry &entry : std::as_const(m_nativeStandaloneOutputLines))
			maxLineNumber = qMax(maxLineNumber, entry.lineNumber);
		if (maxLineNumber <= 0)
		{
			qint64 nextLineNumber = 1;
			for (WorldRuntime::LineEntry &entry : m_nativeStandaloneOutputLines)
				entry.lineNumber = nextLineNumber++;
			m_nativeStandaloneNextLineNumber = nextLineNumber;
		}
		else
			m_nativeStandaloneNextLineNumber = maxLineNumber + 1;
		rebuildNativeRenderCacheFromLineEntries(m_nativeStandaloneOutputLines, false);
	}

	const NativeOutputRenderLines &renderLines = nativeOutputRenderLines();
	if (renderLines.isEmpty())
		clearNativeOutputSelection(true, true);
	else
		applyPendingNativeSelectionRenderDelta(renderLines);
	syncOutputTextVisibilityForNativeCanvas();
	syncNativeOutputScrollBarsFromLayout(renderLines);
	notifyAccessibleOutputPresented(renderLines);
	if (m_commandInteractionEnabled)
	{
		if (m_scrollbackSplitActive)
			scrollViewToEnd(m_liveOutput);
		else
			scrollViewToEnd(m_output);
	}
	primeNativeOutputCaches();
	if (m_runtime)
		synchronizeRuntimePartialOutputPresentation();
	requestSemanticOutputRepaint(SemanticOutputRepaint::Full);
}

void WorldView::restoreOutputFromPersistedLines(const QVector<WorldRuntime::LineEntry> &lines)
{
	restoreOutputFromPersistedLines(IndexedRingBuffer<WorldRuntime::LineEntry>(lines));
}

void WorldView::rebuildOutputFromLines(const IndexedRingBuffer<WorldRuntime::LineEntry> &lines)
{
	restoreOutputFromPersistedLines(lines);
}

void WorldView::rebuildOutputFromLines(const QVector<WorldRuntime::LineEntry> &lines)
{
	restoreOutputFromPersistedLines(lines);
}

void WorldView::outputDefaultSpanColours(QColor &fore, QColor &back) const
{
	fore = m_outputTextColour;
	back = m_outputBackground;
	if (m_output)
	{
		if (!fore.isValid())
			fore = m_output->palette().color(QPalette::Text);
		if (!back.isValid())
			back = m_output->palette().color(QPalette::Base);
	}
	if (!fore.isValid())
		fore = palette().color(QPalette::Text);
	if (!back.isValid())
		back = palette().color(QPalette::Base);
}

void WorldView::refreshTimestampRenderSettings()
{
	m_outputTimestampRenderSettings = {};
	m_inputTimestampRenderSettings  = {};
	m_notesTimestampRenderSettings  = {};
	if (!m_runtime)
		return;

	const QMap<QString, QString> &attrs = m_runtime->worldAttributes();
	const auto                    resolveTimestampSettings =
	    [this, &attrs](const QString &preambleKey, const QString &textColourKey, const QString &backColourKey)
	{
		TimestampRenderSettings settings;
		settings.preamble = attrs.value(preambleKey);
		settings.enabled  = !settings.preamble.isEmpty();
		if (!settings.enabled)
			return settings;

		settings.fore = parseColor(attrs.value(textColourKey));
		settings.back = parseColor(attrs.value(backColourKey));
		if (!settings.fore.isValid() && m_output)
			settings.fore = m_output->palette().color(QPalette::Text);
		if (!settings.back.isValid())
		{
			if (m_outputBackground.isValid())
				settings.back = m_outputBackground;
			else if (m_output)
				settings.back = m_output->palette().color(QPalette::Base);
		}
		if (!settings.fore.isValid())
			settings.fore = palette().color(QPalette::Text);
		if (!settings.back.isValid())
			settings.back = palette().color(QPalette::Base);
		return settings;
	};

	m_outputTimestampRenderSettings = resolveTimestampSettings(
	    QStringLiteral("timestamp_output"), QStringLiteral("timestamp_output_text_colour"),
	    QStringLiteral("timestamp_output_back_colour"));
	m_inputTimestampRenderSettings = resolveTimestampSettings(QStringLiteral("timestamp_input"),
	                                                          QStringLiteral("timestamp_input_text_colour"),
	                                                          QStringLiteral("timestamp_input_back_colour"));
	m_notesTimestampRenderSettings = resolveTimestampSettings(QStringLiteral("timestamp_notes"),
	                                                          QStringLiteral("timestamp_notes_text_colour"),
	                                                          QStringLiteral("timestamp_notes_back_colour"));
}

void WorldView::buildDisplayLine(const WorldRuntime::LineEntry &entry, const QDateTime &previousLineTime,
                                 QString &displayText, QVector<WorldRuntime::StyleSpan> &displaySpans) const
{
	if (displaySpans.isEmpty() && !displayText.isEmpty())
	{
		WorldRuntime::StyleSpan span;
		span.length = sizeToInt(displayText.size());
		QColor fore;
		QColor back;
		outputDefaultSpanColours(fore, back);
		span.fore = fore;
		span.back = back;
		displaySpans.push_back(span);
	}

	if (!m_runtime)
		return;

	const TimestampRenderSettings *timestampSettings = &m_outputTimestampRenderSettings;
	if (entry.flags & WorldRuntime::LineNote)
		timestampSettings = &m_notesTimestampRenderSettings;
	else if (entry.flags & WorldRuntime::LineInput)
		timestampSettings = &m_inputTimestampRenderSettings;
	if (!timestampSettings->enabled)
		return;

	const QDateTime lineTime   = entry.time.isValid() ? entry.time : QDateTime::currentDateTimeUtc();
	const QDateTime worldStart = m_runtime->worldStartTime();
	const double    elapsed    = (worldStart.isValid() && lineTime.isValid())
	                                 ? (static_cast<double>(worldStart.msecsTo(lineTime)) / 1000.0)
	                                 : 0.0;
	const double    delta      = (previousLineTime.isValid() && lineTime.isValid())
	                                 ? (static_cast<double>(previousLineTime.msecsTo(lineTime)) / 1000.0)
	                                 : 0.0;

	QString         preamble = timestampSettings->preamble;
	preamble.replace(QStringLiteral("%e"), QStringLiteral("%1").arg(elapsed, 0, 'f', 6));
	preamble.replace(QStringLiteral("%D"), QStringLiteral("%1").arg(delta, 10, 'f', 6));
	preamble = m_runtime->formatTime(lineTime, preamble, false);
	if (preamble.isEmpty())
		return;

	WorldRuntime::StyleSpan prefixSpan;
	prefixSpan.length  = sizeToInt(preamble.size());
	prefixSpan.fore    = timestampSettings->fore;
	prefixSpan.back    = timestampSettings->back;
	prefixSpan.changed = true;

	displayText.prepend(preamble);
	displaySpans.prepend(prefixSpan);
}

QColor WorldView::parseColor(const QString &value)
{
	if (value.isEmpty())
		return {};

	QColor color(value);
	if (color.isValid())
		return color;

	bool      ok      = false;
	const int numeric = value.toInt(&ok);
	if (ok)
	{
		const int r = (numeric >> 16) & 0xFF;
		const int g = (numeric >> 8) & 0xFF;
		const int b = numeric & 0xFF;
		return {r, g, b};
	}

	return {};
}

const QSet<QString> &WorldView::runtimeSettingsAttributeKeys()
{
	return worldViewRuntimeSettingsAttributeKeys();
}

const QSet<QString> &WorldView::runtimeSettingsMultilineAttributeKeys()
{
	return worldViewRuntimeSettingsMultilineAttributeKeys();
}

bool WorldView::runtimeSettingValuesEquivalent(const QString &key, const QString &before,
                                               const QString &after)
{
	if (before == after)
		return true;
	if (const auto &enabledBoolKeys = worldViewEnabledBooleanAttributeKeys(); enabledBoolKeys.contains(key))
		return isEnabledFlagValue(before) == isEnabledFlagValue(after);
	if (const auto &disabledBoolKeys = worldViewDisabledBooleanAttributeKeys();
	    disabledBoolKeys.contains(key))
		return isDisabledFlagValue(before) == isDisabledFlagValue(after);
	if (const auto &numericKeys = worldViewNumericAttributeKeys(); numericKeys.contains(key))
		return canonicalWorldViewNumericValue(key, before) == canonicalWorldViewNumericValue(key, after);
	if (const auto &colorKeys = worldViewColorAttributeKeys(); colorKeys.contains(key))
	{
		const QColor beforeColor = parseColor(before);
		const QColor afterColor  = parseColor(after);
		if (!beforeColor.isValid() && !afterColor.isValid())
			return true;
		return beforeColor.isValid() && afterColor.isValid() && beforeColor.rgba() == afterColor.rgba();
	}
	return before == after;
}

bool WorldView::runtimeMultilineSettingValuesEquivalent(const QString &key, const QString &before,
                                                        const QString &after)
{
	if (!runtimeSettingsMultilineAttributeKeys().contains(key))
		return before == after;
	return before == after;
}

QSet<QString> WorldView::changedRuntimeSettingsAttributeKeys(const QMap<QString, QString> &before,
                                                             const QMap<QString, QString> &after)
{
	QSet<QString> changedKeys;
	for (const QString &key : runtimeSettingsAttributeKeys())
	{
		if (!runtimeSettingValuesEquivalent(key, before.value(key), after.value(key)))
			changedKeys.insert(key);
	}
	return changedKeys;
}

QSet<QString> WorldView::changedRuntimeSettingsMultilineAttributeKeys(
    const QMap<QString, QString> &beforeMultiline, const QMap<QString, QString> &afterMultiline,
    const QMap<QString, QString> &beforeAttributes, const QMap<QString, QString> &afterAttributes)
{
	QSet<QString> changedKeys;
	for (const QString &key : runtimeSettingsMultilineAttributeKeys())
	{
		QString beforeValue = beforeMultiline.value(key);
		QString afterValue  = afterMultiline.value(key);
		if (key == QStringLiteral("tab_completion_defaults"))
		{
			if (beforeValue.isEmpty())
				beforeValue = beforeAttributes.value(key);
			if (afterValue.isEmpty())
				afterValue = afterAttributes.value(key);
		}
		if (!runtimeMultilineSettingValuesEquivalent(key, beforeValue, afterValue))
			changedKeys.insert(key);
	}
	return changedKeys;
}

bool WorldView::runtimeSettingsNeedFullRebuild(const QSet<QString> &changedAttributeKeys,
                                               const QSet<QString> &changedMultilineKeys)
{
	const auto hasAnyChangedKeys = [](const QSet<QString> &changedKeys, const QSet<QString> &interestingKeys)
	{
		return std::ranges::any_of(changedKeys, [&interestingKeys](const QString &key)
		                           { return interestingKeys.contains(key); });
	};

	return hasAnyChangedKeys(changedAttributeKeys, runtimeSettingsRebuildAttributeKeys()) ||
	       hasAnyChangedKeys(changedMultilineKeys, runtimeSettingsRebuildMultilineAttributeKeys());
}

const QSet<QString> &WorldView::runtimeSettingsRebuildAttributeKeys()
{
	return worldViewRuntimeSettingsRebuildAttributeKeys();
}

const QSet<QString> &WorldView::runtimeSettingsRebuildMultilineAttributeKeys()
{
	return worldViewRuntimeSettingsRebuildMultilineAttributeKeys();
}

QFont::Weight WorldView::mapFontWeight(int weight)
{
	if (weight >= 700)
		return QFont::Bold;
	if (weight >= 600)
		return QFont::DemiBold;
	if (weight >= 500)
		return QFont::Medium;
	return QFont::Normal;
}

void WorldView::paintNativeOutputBackground(QPainter *painter, const QRegion &updateRegion) const
{
	if (!painter)
		return;
	const QRect viewportRect = painter->viewport();
	QRegion     clippedUpdateRegion =
	    (updateRegion.isEmpty() ? QRegion(viewportRect) : updateRegion).intersected(viewportRect);
	if (clippedUpdateRegion.isEmpty())
		return;

	QRegion      backgroundFillRegion = clippedUpdateRegion;
	const QImage backgroundImage      = m_runtime ? m_runtime->backgroundImage() : QImage();
	if (m_nativeOutputCompositionActive && m_nativeOutputPaintPlan.valid &&
	    m_nativeBackgroundImageCoverage.sourceKey == backgroundImage.cacheKey())
		backgroundFillRegion -= m_nativeOutputPaintPlan.backgroundImageOpaque;
	painter->save();
	painter->setClipRegion(backgroundFillRegion);
	painter->setRenderHint(QPainter::SmoothPixmapTransform, true);

	const auto drawImageToRect = [painter](const QRect &targetRect, const QImage &image)
	{ painter->drawImage(targetRect, image); };

	const QColor back = m_outputBackground.isValid() ? m_outputBackground : QColor(0, 0, 0);
	if (!backgroundFillRegion.isEmpty())
		painter->fillRect(backgroundFillRegion.boundingRect(), back);
	if (!backgroundFillRegion.isEmpty())
		paintTextRectangleCompatibilityFrame(painter, backgroundFillRegion);
	painter->setClipRegion(clippedUpdateRegion);

	if (!m_runtime)
	{
		painter->restore();
		return;
	}

	QRegion imageUpdateRegion = clippedUpdateRegion;
	if (m_nativeOutputCompositionActive && m_nativeOutputPaintPlan.valid &&
	    m_nativeBackgroundImageCoverage.sourceKey == backgroundImage.cacheKey())
		imageUpdateRegion &= m_nativeOutputPaintPlan.backgroundImageVisible;
	if (imageUpdateRegion.isEmpty())
	{
		painter->restore();
		return;
	}
	painter->setClipRegion(imageUpdateRegion);
	const QRect imageUpdateRect = imageUpdateRegion.boundingRect();
	const QSize clientSize      = m_outputStack ? m_outputStack->size() : size();
	const QSize ownerSize       = size();
	const auto  drawTiledImageClipped =
	    [painter, &imageUpdateRect, &imageUpdateRegion, &clientSize](const QImage &image)
	{
		if (image.isNull())
			return;
		const QSize tileSize   = imageLogicalSize(image);
		const int   tileWidth  = tileSize.width();
		const int   tileHeight = tileSize.height();
		if (tileWidth <= 0 || tileHeight <= 0)
			return;
		const QRect paintBounds =
		    imageUpdateRect.intersected(QRect(0, 0, clientSize.width(), clientSize.height()));
		if (paintBounds.isEmpty())
			return;
		const int startX = (paintBounds.left() / tileWidth) * tileWidth;
		const int startY = (paintBounds.top() / tileHeight) * tileHeight;
		for (int x = startX; x <= paintBounds.right(); x += tileWidth)
		{
			for (int y = startY; y <= paintBounds.bottom(); y += tileHeight)
				if (imageUpdateRegion.intersects(QRect(QPoint(x, y), tileSize)))
					painter->drawImage(QPoint(x, y), image);
		}
	};

	const QImage image = m_runtime->backgroundImage();
	if (!image.isNull())
	{
		const int mode = m_runtime->backgroundImageMode();
		if (mode == 13)
		{
			drawTiledImageClipped(image);
		}
		else
		{
			const QRect rect = positionImageRect(image.size(), clientSize, ownerSize, mode);
			if (imageUpdateRegion.intersects(rect))
				drawImageToRect(rect, image);
		}
	}

	painter->restore();
}

QRegion WorldView::textRectangleCompatibilityRegionWithin(const QRect &bounds) const
{
	if (bounds.isEmpty() || !m_outputStack || !m_runtime)
		return {};

	const WorldRuntime::TextRectangleSettings &settings = m_runtime->textRectangle();
	if (!hasConfiguredTextRectangle(settings))
		return {};

	const QRect outputRect = m_outputStack->rect();
	const QRect textRect   = outputTextRectangleUnreserved().intersected(outputRect);
	if (outputRect.isEmpty() || textRect.isEmpty())
		return {};

	const QRect frameRect = expandedTextRectangleFrame(textRect, settings.borderOffset, outputRect);
	if (frameRect.isEmpty())
		return {};

	QRegion      compatibilityRegion;
	const QBrush outsideBrush = MiniWindowUtils::makeBrush(settings.outsideFillStyle, settings.borderColour,
	                                                       settings.outsideFillColour);
	if (outsideBrush.style() != Qt::NoBrush)
		compatibilityRegion += QRegion(bounds.intersected(outputRect)).subtracted(QRegion(frameRect));

	const int    borderWidth = effectiveTextRectangleBorderWidth(frameRect, settings.borderWidth);
	const QColor borderColor = MiniWindowUtils::colorFromRefOrTransparent(settings.borderColour);
	if (borderWidth > 0 && borderColor.alpha() != 0)
	{
		const QRect innerRect = frameRect.adjusted(borderWidth, borderWidth, -borderWidth, -borderWidth);
		compatibilityRegion += QRegion(frameRect).subtracted(QRegion(innerRect));
	}

	return compatibilityRegion.intersected(bounds);
}

QRegion
WorldView::textRectangleChangeDirtyRegion(const WorldRuntime::TextRectangleSettings &previousSettings,
                                          const WorldRuntime::TextRectangleSettings &currentSettings) const
{
	if (!m_outputStack)
		return {};

	const QRect clientRect(QPoint(0, 0), m_outputStack->size());
	if (clientRect.isEmpty())
		return {};

	const QBrush previousOutsideBrush = MiniWindowUtils::makeBrush(
	    previousSettings.outsideFillStyle, previousSettings.borderColour, previousSettings.outsideFillColour);
	const QBrush currentOutsideBrush = MiniWindowUtils::makeBrush(
	    currentSettings.outsideFillStyle, currentSettings.borderColour, currentSettings.outsideFillColour);
	if (previousOutsideBrush != currentOutsideBrush)
		return clientRect;

	const auto affectedFrame = [&clientRect](const WorldRuntime::TextRectangleSettings &settings)
	{
		if (!hasConfiguredTextRectangle(settings))
			return clientRect;
		const QRect textRect = normalizeTextRectangleForClient(settings, clientRect.size());
		return expandedTextRectangleFrame(textRect, settings.borderOffset, clientRect);
	};

	const QRect dirtyRect = affectedFrame(previousSettings).united(affectedFrame(currentSettings));
	return dirtyRect.isEmpty() ? QRegion() : QRegion(expandedTextRectangleFrame(dirtyRect, 1, clientRect));
}

void WorldView::invalidateTextRectangleChange(
    const WorldRuntime::TextRectangleSettings &previousSettings,
    const WorldRuntime::TextRectangleSettings &currentSettings) const
{
	if (!m_nativeOutputCanvas)
		return;

	const QRegion dirtyRegion = textRectangleChangeDirtyRegion(previousSettings, currentSettings);
	if (!dirtyRegion.isEmpty())
		requestNativeOutputRepaintRegion(dirtyRegion);
}

void WorldView::paintMiniWindows(QPainter *painter, const bool underneath, const QRegion &updateRegion) const
{
	if (!m_commandInteractionEnabled || !m_runtime || !painter || m_outputProjectionActive)
		return;
	const QRegion damage = (updateRegion.isEmpty() ? QRegion(painter->viewport()) : updateRegion)
	                           .intersected(painter->viewport());
	if (damage.isEmpty())
		return;
	if (!m_nativeOutputCompositionActive)
		prepareNativeOutputPaintPlan();
	const NativeOutputPaintPlan &plan = m_nativeOutputPaintPlan;
	if (!plan.valid)
		return;

	const auto drawSource = [&](const QImage &image, const QRect &drawRect, const bool scaled,
	                            const bool tiled, const QRegion &region)
	{
		if (image.isNull() || region.isEmpty())
			return;
		painter->save();
		painter->setClipRegion(region);
		painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
		if (tiled)
		{
			const QSize tileSize = imageLogicalSize(image);
			if (!tileSize.isEmpty())
			{
				const QRect bounds = region.boundingRect();
				const int   firstX = bounds.left() / tileSize.width() * tileSize.width();
				const int   firstY = bounds.top() / tileSize.height() * tileSize.height();
				for (int y = firstY; y <= bounds.bottom(); y += tileSize.height())
					for (int x = firstX; x <= bounds.right(); x += tileSize.width())
						if (region.intersects(QRect(QPoint(x, y), tileSize)))
							painter->drawImage(QPoint(x, y), image);
			}
		}
		else if (scaled)
			painter->drawImage(drawRect, image);
		else
			painter->drawImage(drawRect.topLeft(), image);
		painter->restore();
	};

	if (!underneath)
	{
		if (plan.state.bleedBackground)
		{
			const QRegion fill = damage.intersected(plan.foregroundBaseVisible);
			if (!fill.isEmpty())
			{
				painter->save();
				painter->setClipRegion(fill);
				painter->fillRect(fill.boundingRect(),
				                  m_outputBackground.isValid() ? m_outputBackground : QColor(0, 0, 0));
				painter->restore();
			}
		}
		drawSource(m_runtime->foregroundImage(), m_nativeForegroundImageCoverage.drawRect,
		           m_nativeForegroundImageCoverage.scaled, m_nativeForegroundImageCoverage.tiled,
		           damage.intersected(plan.foregroundImageVisible));
	}

	for (const auto &entry : plan.windows)
	{
		if (entry.underneath != underneath)
			continue;
		const QRegion region = damage.intersected(entry.visible);
		if (region.isEmpty())
			continue;
		MiniWindow *window = m_runtime->miniWindowMutable(entry.name);
		const auto  found  = plan.state.windows.constFind(entry.name);
		if (!window || found == plan.state.windows.cend() || window->runtimeId != entry.runtimeId ||
		    window->backingSurface().cacheKey() != found->sourceKey)
		{
			requestNativeOutputRepaint();
			continue;
		}
		const QImage *image = &window->backingSurface();
		if (found->transparent)
		{
			if (window->transparentSurfaceCache.isNull() ||
			    window->transparentSurfaceSourceKey != found->sourceKey ||
			    window->transparentSurfaceKeyRgb != found->transparentKey)
			{
				window->transparentSurfaceCache =
				    transparentColorKeyedCopy(window->backingSurface(), found->transparentKey);
				window->transparentSurfaceSourceKey = found->sourceKey;
				window->transparentSurfaceKeyRgb    = found->transparentKey;
			}
			image = &window->transparentSurfaceCache;
		}
		drawSource(*image, found->drawRect, found->scaled, found->tiled, region);
	}
}

void WorldView::miniWindowLayerPainted(const bool underneath, const QRegion &paintedRegion) const
{
	if (paintedRegion.isEmpty())
		return;

	QRegion &pendingDirtyRegion =
	    underneath ? m_pendingMiniWindowUnderlayDirtyRegion : m_pendingMiniWindowOverlayDirtyRegion;
	if (pendingDirtyRegion.isEmpty())
		return;
	pendingDirtyRegion = pendingDirtyRegion.subtracted(paintedRegion);
	if (pendingDirtyRegion.isEmpty())
		return;

	requestNativeOutputRepaintRegion(pendingDirtyRegion);
}

QPoint WorldView::mapEventToOutputStack(const QPoint &globalPos) const
{
	if (m_outputStack)
		return m_outputStack->mapFromGlobal(globalPos);
	return mapFromGlobal(globalPos);
}

QPoint WorldView::mapEventToOutputStack(const QPointF &localPos, const QWidget *source) const
{
	if (m_outputStack && source)
	{
		if (source == m_outputStack || m_outputStack->isAncestorOf(source))
			return source->mapTo(m_outputStack, localPos.toPoint());
		return m_outputStack->mapFromGlobal(source->mapToGlobal(localPos.toPoint()));
	}
	if (m_outputStack)
		return m_outputStack->mapFromGlobal(localPos.toPoint());
	return localPos.toPoint();
}

MiniWindow *WorldView::hitTestMiniWindow(const QPoint &localPos, QString &hotspotId, QString &windowName,
                                         bool includeUnderneath) const
{
	Q_UNUSED(includeUnderneath);
	hotspotId.clear();
	windowName.clear();
	if (!m_runtime || !m_outputStack)
		return nullptr;

	const auto  windows        = m_runtime->sortedMiniWindowsMutable();
	MiniWindow *fallbackWindow = nullptr;
	QString     fallbackWindowName;
	for (MiniWindow *window : windows | std::views::reverse)
	{
		if (!window || !window->show || window->temporarilyHide)
			continue;
		// MUSHclient parity: underneath or ignore-mouse windows are never mouse-interactive.
		if ((window->flags & kMiniWindowDrawUnderneath) || (window->flags & kMiniWindowIgnoreMouse))
			continue;
		if (window->rect.width() <= 0 || window->rect.height() <= 0)
			continue;
		if (!window->rect.contains(localPos))
			continue;
		if (!fallbackWindow)
		{
			fallbackWindow     = window;
			fallbackWindowName = window->name;
		}
		const QPoint relative = miniWindowDisplayToContent(window, localPos - window->rect.topLeft());
		for (auto hit = window->hotspots.constBegin(); hit != window->hotspots.constEnd(); ++hit)
		{
			if (hit.value().rect.contains(relative))
			{
				hotspotId  = hit.key();
				windowName = window->name;
				return window;
			}
		}
	}

	if (fallbackWindow)
	{
		windowName = fallbackWindowName;
		return fallbackWindow;
	}

	return nullptr;
}

void WorldView::callHotspotCallback(const MiniWindow *window, const QString &hotspotId,
                                    const QString &callbackName, int flags,
                                    const bool queueWhenCallbackLaneBusy) const
{
	if (!window || callbackName.isEmpty() || hotspotId.isEmpty())
		return;
	if (!m_runtime)
		return;
	// These values must remain owned across the synchronous Lua callback, which may replace the window state.
	QString windowName     = window->name;
	QString callbackPlugin = window->callbackPlugin;
	m_runtime->publishMiniWindowPresentation(windowName);
	m_runtime->setWordUnderMenu(QString(), true);
	bool ok;
	if (callbackPlugin.isEmpty())
		ok = m_runtime->callWorldHotspotFunction(callbackName, flags, hotspotId, windowName,
		                                         queueWhenCallbackLaneBusy,
		                                         m_windowAddHotspotReentryBlockedForMouseDispatch);
	else
		ok = m_runtime->callPluginHotspotFunction(callbackPlugin, callbackName, flags, hotspotId, windowName,
		                                          queueWhenCallbackLaneBusy,
		                                          m_windowAddHotspotReentryBlockedForMouseDispatch);
	if (miniWindowMouseDebugEnabled())
	{
		miniWindowMouseDebug(QStringLiteral("callback window=%1 hotspot=%2 plugin=%3 fn=%4 flags=0x%5 ok=%6")
		                         .arg(windowName, hotspotId,
		                              callbackPlugin.isEmpty() ? QStringLiteral("<world>") : callbackPlugin,
		                              callbackName, QString::number(flags, 16),
		                              ok ? QStringLiteral("1") : QStringLiteral("0")));
	}
}

bool WorldView::cancelMouseOver(MiniWindow *window, QString hotspotId)
{
	if (!window || hotspotId.isEmpty())
		return false;
	// The hotspot ID is owned by this call because callers commonly pass window->mouseOverHotspot itself.
	// Retain the window identity before clearing or dispatching Lua mutations as well.
	const QString stableHotspotId  = std::move(hotspotId);
	QString       stableWindowName = window->name;
	const auto    it               = window->hotspots.find(stableHotspotId);
	const quint64 instanceId       = it != window->hotspots.end() ? it->instanceId : 0;
	const QString cancelCallback   = it != window->hotspots.end() ? it->cancelMouseOver : QString();
	if (!cancelCallback.isEmpty())
		callHotspotCallback(window, stableHotspotId, cancelCallback, withMiniWindowModifierFlags(0));
	if (MiniWindow *currentWindow = m_runtime ? m_runtime->miniWindowMutable(stableWindowName) : nullptr;
	    currentWindow && currentWindow->mouseOverHotspot == stableHotspotId)
	{
		currentWindow->mouseOverHotspot.clear();
		m_runtime->publishMiniWindowPresentation(stableWindowName);
	}
	invalidateMiniWindowHotspotInteraction(stableWindowName, stableHotspotId, instanceId);
	clearPendingHotspotTooltip();
	clearHotspotCursor();
	return !cancelCallback.isEmpty();
}

void WorldView::clearHotspotCursor()
{
	applyOutputCursor(nullptr);
}

void WorldView::setMiniWindowCallbackMousePosition(MiniWindow &window, const QPoint &displayLocal,
                                                   const bool updateWindowRelativePosition,
                                                   const bool exposeCanonicalClientPosition) const
{
	window.clientMousePosition =
	    exposeCanonicalClientPosition && m_runtime
	        ? m_runtime->canonicalMiniWindowClientPosition(displayLocal, window.flags)
	        : displayLocal;
	if (updateWindowRelativePosition)
	{
		window.lastMousePosition =
		    miniWindowDisplayToContentUnbounded(&window, displayLocal - window.rect.topLeft());
		window.lastMouseUpdate++;
	}
	if (m_runtime)
		m_runtime->publishMiniWindowPresentation(window.name);
}

void WorldView::scheduleCapturedMiniWindowDragMove(const QPoint &callbackLocal)
{
	m_pendingCapturedMiniWindowDragMoveLocal = callbackLocal;
	m_hasPendingCapturedMiniWindowDragMove   = true;
	if (m_capturedMiniWindowDragMoveDrainQueued)
		return;

	const quint64 captureGeneration         = m_miniWindowCaptureGeneration;
	m_capturedMiniWindowDragMoveDrainQueued = QMetaObject::invokeMethod(
	    this,
	    [this, captureGeneration]
	    {
		    if (captureGeneration != m_miniWindowCaptureGeneration)
			    return;
		    m_capturedMiniWindowDragMoveDrainQueued = false;
		    dispatchPendingCapturedMiniWindowDragMove();
	    },
	    Qt::QueuedConnection);
	if (!m_capturedMiniWindowDragMoveDrainQueued)
		dispatchPendingCapturedMiniWindowDragMove();
}

void WorldView::flushPendingCapturedMiniWindowDragMove(const QPoint &callbackLocal)
{
	if (!m_hasPendingCapturedMiniWindowDragMove)
		return;
	m_pendingCapturedMiniWindowDragMoveLocal = callbackLocal;
	m_capturedMiniWindowDragMoveDrainQueued  = false;
	dispatchPendingCapturedMiniWindowDragMove();
}

void WorldView::dispatchPendingCapturedMiniWindowDragMove()
{
	if (!m_hasPendingCapturedMiniWindowDragMove)
		return;
	m_hasPendingCapturedMiniWindowDragMove = false;
	if (!m_runtime || m_capturedWindowName.isEmpty())
		return;

	MiniWindow *captured = m_runtime->miniWindowMutable(m_capturedWindowName);
	if (!captured || captured->mouseDownHotspot.isEmpty())
		return;

	setMiniWindowCallbackMousePosition(*captured, m_pendingCapturedMiniWindowDragMoveLocal, true, true);
	const QString down = captured->mouseDownHotspot;
	auto          it   = captured->hotspots.find(down);
	if (it == captured->hotspots.end())
		return;

	const QString moveCallback = it->moveCallback;
	if (!moveCallback.isEmpty())
	{
		QScopedValueRollback constraintTarget(m_geometryConstrainedMiniWindowName, captured->name);
		callHotspotCallback(captured, down, moveCallback,
		                    withMiniWindowModifierFlags(captured->flagsOnMouseDown));
	}
}

void WorldView::startMiniWindowMouseCapture()
{
	m_mouseCaptured = true;
	if (!m_miniWindowCaptureEventFilterInstalled && qApp)
	{
		qApp->installEventFilter(this);
		m_miniWindowCaptureEventFilterInstalled = true;
	}
}

void WorldView::stopMiniWindowMouseCapture()
{
	if (m_miniWindowCaptureEventFilterInstalled && qApp)
	{
		qApp->removeEventFilter(this);
		m_miniWindowCaptureEventFilterInstalled = false;
	}
	m_mouseCaptured = false;
}

bool WorldView::clearMiniWindowMouseCaptureState()
{
	const bool endedDragCapture = isMiniWindowDragCaptureActive();
	if (++m_miniWindowCaptureGeneration == 0)
		++m_miniWindowCaptureGeneration;
	stopMiniWindowMouseCapture();
	m_capturedWindowName.clear();
	m_capturedMiniWindowDragActive          = false;
	m_hasCapturedMiniWindowPressLocal       = false;
	m_hasPendingCapturedMiniWindowDragMove  = false;
	m_capturedMiniWindowDragMoveDrainQueued = false;
	return endedDragCapture;
}

bool WorldView::handleCapturedMiniWindowMouseEvent(QObject *watched, const QMouseEvent *event)
{
	if (!m_mouseCaptured || !event)
		return false;
	auto *watchedWidget = qobject_cast<QWidget *>(watched);
	if (!watchedWidget)
		return false;

	const QWidget *const ownerWindow = window();
	if (ownerWindow && watchedWidget->window() != ownerWindow)
		return false;

	switch (event->type())
	{
	case QEvent::MouseMove:
		return handleMiniWindowMouseMove(event, watchedWidget);
	case QEvent::MouseButtonRelease:
		return handleMiniWindowMouseRelease(event, watchedWidget);
	default:
		return false;
	}
}

void WorldView::applyOutputCursor(const QCursor *cursor)
{
	if (cursor)
	{
		if (m_hasAppliedOutputCursor && m_appliedOutputCursor == *cursor)
			return;
	}
	else if (!m_hasAppliedOutputCursor)
	{
		return;
	}

	auto apply = [cursor](QWidget *widget)
	{
		if (!widget)
			return;
		if (cursor)
			widget->setCursor(*cursor);
		else
			widget->unsetCursor();
	};

	apply(this);
	apply(m_outputContainer);
	apply(m_outputStack);
	apply(m_outputSplitter);
	apply(m_nativeOutputCanvas);
	apply(m_output);
	apply(m_output ? m_output->viewport() : nullptr);
	apply(m_liveOutput);
	apply(m_liveOutput ? m_liveOutput->viewport() : nullptr);

	if (cursor)
	{
		m_appliedOutputCursor    = *cursor;
		m_hasAppliedOutputCursor = true;
	}
	else
	{
		m_hasAppliedOutputCursor = false;
	}
}

void WorldView::updateHotspotCursor(MiniWindow *window, const QString &hotspotId)
{
	if (!window || hotspotId.isEmpty())
	{
		clearHotspotCursor();
		return;
	}
	const auto it = window->hotspots.find(hotspotId);
	if (it == window->hotspots.end())
	{
		clearHotspotCursor();
		return;
	}
	const int cursorCode = it->cursor;
	if (cursorCode == -1)
	{
		clearHotspotCursor();
		return;
	}
	const QCursor cursor = hotspotCursor(cursorCode);
	applyOutputCursor(&cursor);
}

int WorldView::computeMiniWindowMouseFlags(const QMouseEvent *event, bool doubleClick, int baseFlags)
{
	Q_UNUSED(event);
	int flags = baseFlags;
	if (doubleClick)
		flags |= kMiniMouseDouble;
	return withMiniWindowModifierFlags(flags);
}

bool WorldView::handleMiniWindowMouseLeave(const QPoint &reportedPosition)
{
	if (!m_commandInteractionEnabled)
		return false;
	if (!m_runtime)
	{
		clearPendingHotspotTooltip();
		m_hoverWindowName.clear();
		return false;
	}
	m_lastMousePos    = reportedPosition;
	m_hasLastMousePos = true;
	emit callbackCommandUiPresentationChanged();
	m_runtime->notifyMiniWindowMouseMoved(reportedPosition.x(), reportedPosition.y(), QString());
	if (m_hoverWindowName.isEmpty())
		return false;
	MiniWindow *window = m_runtime->miniWindowMutable(m_hoverWindowName);
	if (window && !window->mouseOverHotspot.isEmpty())
		cancelMouseOver(window, window->mouseOverHotspot);
	clearPendingHotspotTooltip();
	m_hoverWindowName.clear();
	return true;
}

bool WorldView::handleMiniWindowMouseMove(const QMouseEvent *event, const QWidget *source)

{
	return handleMiniWindowMouseMove(event, source, true);
}

bool WorldView::handleMiniWindowMouseMove(const QMouseEvent *event, const QWidget *source,
                                          const bool invokeRepeatedMouseOverCallback)

{
	return handleMiniWindowMouseMove(event, source, invokeRepeatedMouseOverCallback, nullptr);
}

bool WorldView::handleMiniWindowMouseMove(const QMouseEvent *event, const QWidget *source,
                                          const bool                          invokeRepeatedMouseOverCallback,
                                          const MiniWindowHotspotInstanceMap *requiredAddedHotspots)
{
	if (!m_commandInteractionEnabled || !m_runtime || !m_outputStack)
		return false;
	QScopedValueRollback mouseDispatchGuard(m_windowAddHotspotReentryBlockedForMouseDispatch,
	                                        m_windowAddHotspotReentryBlockedForMouseDispatch ||
	                                            requiredAddedHotspots != nullptr);

	const QPoint         globalPos  = event->globalPosition().toPoint();
	const QPoint         local      = mapEventToOutputStack(event->position(), source);
	QPoint               hitLocal   = local;
	const QRect          outputRect = m_outputStack->rect();
	if (!outputRect.contains(hitLocal))
	{
		if (m_capturedWindowName.isEmpty())
		{
			handleMiniWindowMouseLeave();
			return false;
		}
	}
	const bool   dragCaptureActive = isMiniWindowDragCaptureActive();
	const QPoint callbackLocal =
	    dragCaptureActive ? MiniWindowUtils::constrainCapturedDragPosition(hitLocal, m_outputStack->size())
		                  : hitLocal;
	m_lastMousePos    = hitLocal;
	m_hasLastMousePos = true;
	emit          callbackCommandUiPresentationChanged();

	QString       hotspotId;
	QString       windowName;
	MiniWindow   *window                      = hitTestMiniWindow(hitLocal, hotspotId, windowName);
	const QString initialHoverWindowName      = m_hoverWindowName;
	const auto    publishPresentationOnReturn = qScopeGuard(
	    [this, &windowName, initialHoverWindowName]
	    {
		    if (!m_runtime)
			    return;
		    QSet<QString> names{windowName, initialHoverWindowName, m_hoverWindowName, m_capturedWindowName};
		    names.remove(QString());
		    for (const QString &name : std::as_const(names))
			    m_runtime->publishMiniWindowPresentation(name);
	    });
	Q_UNUSED(publishPresentationOnReturn);
	const auto requiredAddedHotspotMatches = [&]
	{
		if (!window || hotspotId.isEmpty())
			return false;
		const auto candidateWindow = requiredAddedHotspots->constFind(windowName);
		if (candidateWindow == requiredAddedHotspots->constEnd())
			return false;
		const auto candidateHotspot = candidateWindow->constFind(hotspotId);
		if (candidateHotspot == candidateWindow->constEnd())
			return false;
		const auto currentHotspot = window->hotspots.constFind(hotspotId);
		return currentHotspot != window->hotspots.constEnd() &&
		       currentHotspot->instanceId == candidateHotspot.value();
	};
	if (requiredAddedHotspots && !requiredAddedHotspotMatches())
		return false;
	if (miniWindowMouseDebugEnabled())
	{
		miniWindowMouseDebug(
		    QStringLiteral("move local=(%1,%2) hit=(%3,%4) window=%5 hotspot=%6 captured=%7")
		        .arg(local.x())
		        .arg(local.y())
		        .arg(hitLocal.x())
		        .arg(hitLocal.y())
		        .arg(windowName.isEmpty() ? QStringLiteral("<none>") : windowName)
		        .arg(hotspotId.isEmpty() ? QStringLiteral("<none>") : hotspotId)
		        .arg(m_capturedWindowName.isEmpty() ? QStringLiteral("<none>") : m_capturedWindowName));
	}
	if (m_runtime)
		m_runtime->notifyMiniWindowMouseMoved(hitLocal.x(), hitLocal.y(), windowName,
		                                      m_windowAddHotspotReentryBlockedForMouseDispatch);

	if (!m_capturedWindowName.isEmpty())
	{
		MiniWindow *captured = m_runtime->miniWindowMutable(m_capturedWindowName);
		if (captured)
			setMiniWindowCallbackMousePosition(*captured, callbackLocal, true, dragCaptureActive);
		if (!m_tooltipHotspot.isEmpty())
			hideActiveHotspotTooltip();
		clearPendingHotspotTooltip();
		if (captured && !captured->mouseDownHotspot.isEmpty())
		{
			if (!dragCaptureActive)
				return true;
			if (m_hasCapturedMiniWindowPressLocal && callbackLocal == m_capturedMiniWindowPressLocal)
				return true;
			scheduleCapturedMiniWindowDragMove(callbackLocal);
			return true;
		}
	}
	const QString previousHoverWindow = m_hoverWindowName;
	if (windowName != previousHoverWindow)
	{
		bool cancellationCallbackDispatched = false;
		if (!previousHoverWindow.isEmpty())
		{
			if (MiniWindow *oldWindow = m_runtime->miniWindowMutable(previousHoverWindow); oldWindow)
			{
				oldWindow->lastMousePosition =
				    miniWindowDisplayToContent(oldWindow, hitLocal - oldWindow->rect.topLeft());
				oldWindow->lastMouseUpdate++;
				if (!oldWindow->mouseOverHotspot.isEmpty())
					cancellationCallbackDispatched = cancelMouseOver(oldWindow, oldWindow->mouseOverHotspot);
			}
		}
		if (cancellationCallbackDispatched)
		{
			hotspotId.clear();
			windowName.clear();
			window = hitTestMiniWindow(hitLocal, hotspotId, windowName);
			if (requiredAddedHotspots && !requiredAddedHotspotMatches())
			{
				m_hoverWindowName.clear();
				return true;
			}
		}
		m_hoverWindowName = windowName;
	}

	if (!window)
	{
		if (previousHoverWindow.isEmpty())
			clearHotspotCursor();
		return !previousHoverWindow.isEmpty() || !m_capturedWindowName.isEmpty();
	}

	window->lastMousePosition = miniWindowDisplayToContent(window, hitLocal - window->rect.topLeft());
	window->lastMouseUpdate++;

	const QString currentHotspot = window->mouseOverHotspot;
	if (hotspotId.isEmpty())
	{
		if (!currentHotspot.isEmpty())
			cancelMouseOver(window, currentHotspot);
		clearHotspotCursor();
		return !m_capturedWindowName.isEmpty();
	}

	if (currentHotspot != hotspotId)
	{
		bool cancellationCallbackDispatched = false;
		if (!currentHotspot.isEmpty())
			cancellationCallbackDispatched = cancelMouseOver(window, currentHotspot);
		if (cancellationCallbackDispatched)
		{
			hotspotId.clear();
			windowName.clear();
			window = hitTestMiniWindow(hitLocal, hotspotId, windowName);
			if (requiredAddedHotspots && !requiredAddedHotspotMatches())
			{
				m_hoverWindowName.clear();
				return true;
			}
			m_hoverWindowName = windowName;
			if (!window || hotspotId.isEmpty())
				return true;
			window->lastMousePosition = miniWindowDisplayToContent(window, hitLocal - window->rect.topLeft());
			window->lastMouseUpdate++;
			if (!window->mouseOverHotspot.isEmpty() && window->mouseOverHotspot != hotspotId)
				return true;
		}
		const auto hotspotIt = window->hotspots.find(hotspotId);
		if (hotspotIt == window->hotspots.end())
			return true;
		const quint64 hotspotInstanceId = hotspotIt->instanceId;
		window->mouseOverHotspot        = hotspotId;
		updateHotspotCursor(window, hotspotId);
		const QString mouseOverCallback = hotspotIt->mouseOver;
		if (!mouseOverCallback.isEmpty())
			callHotspotCallback(window, hotspotId, mouseOverCallback, withMiniWindowModifierFlags(0));
		window = m_runtime->miniWindowMutable(windowName);
		if (window)
		{
			const auto refreshedHotspot = window->hotspots.find(hotspotId);
			if (refreshedHotspot != window->hotspots.end() &&
			    refreshedHotspot->instanceId == hotspotInstanceId && !refreshedHotspot->tooltip.isEmpty())
			{
				scheduleMiniWindowHotspotTooltip(*window, hotspotId, *refreshedHotspot,
				                                 formatHotspotTooltip(refreshedHotspot->tooltip), globalPos);
			}
		}
	}
	else
	{
		const auto hotspotIt = window->hotspots.find(hotspotId);
		if (hotspotIt == window->hotspots.end())
			return true;
		const quint64 hotspotInstanceId = hotspotIt->instanceId;
		const int     hotspotFlags      = hotspotIt->flags;
		const QString mouseOverCallback = hotspotIt->mouseOver;
		if (invokeRepeatedMouseOverCallback && (hotspotFlags & 0x01) && !mouseOverCallback.isEmpty())
			callHotspotCallback(window, hotspotId, mouseOverCallback,
			                    withMiniWindowModifierFlags(kMiniMouseNotFirst));
		window = m_runtime->miniWindowMutable(windowName);
		if (window)
		{
			const auto refreshedHotspot = window->hotspots.find(hotspotId);
			if (refreshedHotspot != window->hotspots.end() &&
			    refreshedHotspot->instanceId == hotspotInstanceId && !refreshedHotspot->tooltip.isEmpty())
			{
				scheduleMiniWindowHotspotTooltip(*window, hotspotId, *refreshedHotspot,
				                                 formatHotspotTooltip(refreshedHotspot->tooltip), globalPos);
			}
		}
	}

	return true;
}

bool WorldView::handleMiniWindowMousePress(const QMouseEvent *event, bool doubleClick, const QWidget *source)
{
	if (!m_commandInteractionEnabled || !m_runtime || !m_outputStack)
		return false;

	const QPoint globalPos = event->globalPosition().toPoint();
	const QPoint local     = mapEventToOutputStack(event->position(), source);
	m_lastMousePos         = local;
	m_hasLastMousePos      = true;
	emit callbackCommandUiPresentationChanged();
	if (!m_outputStack->rect().contains(local))
		return false;

	QString       hotspotId;
	QString       windowName;
	MiniWindow   *window                      = hitTestMiniWindow(local, hotspotId, windowName, true);
	const QString initialHoverWindowName      = m_hoverWindowName;
	const auto    publishPresentationOnReturn = qScopeGuard(
	    [this, &windowName, initialHoverWindowName]
	    {
		    if (!m_runtime)
			    return;
		    QSet<QString> names{windowName, initialHoverWindowName, m_hoverWindowName, m_capturedWindowName};
		    names.remove(QString());
		    for (const QString &name : std::as_const(names))
			    m_runtime->publishMiniWindowPresentation(name);
	    });
	Q_UNUSED(publishPresentationOnReturn);
	if (miniWindowMouseDebugEnabled())
	{
		miniWindowMouseDebug(QStringLiteral("press button=%1 dbl=%2 local=(%3,%4) window=%5 hotspot=%6")
		                         .arg(static_cast<int>(event->button()))
		                         .arg(doubleClick ? 1 : 0)
		                         .arg(local.x())
		                         .arg(local.y())
		                         .arg(windowName.isEmpty() ? QStringLiteral("<none>") : windowName)
		                         .arg(hotspotId.isEmpty() ? QStringLiteral("<none>") : hotspotId));
	}
	if (!m_hoverWindowName.isEmpty())
	{
		MiniWindow *hoverWindow                    = m_runtime->miniWindowMutable(m_hoverWindowName);
		bool        cancellationCallbackDispatched = false;
		if (hoverWindow && !hoverWindow->mouseOverHotspot.isEmpty())
			cancellationCallbackDispatched = cancelMouseOver(hoverWindow, hoverWindow->mouseOverHotspot);
		m_hoverWindowName.clear();
		if (cancellationCallbackDispatched)
		{
			hotspotId.clear();
			windowName.clear();
			window = hitTestMiniWindow(local, hotspotId, windowName, true);
		}
	}
	if (!window)
		return false;

	m_hoverWindowName = windowName;
	if (!window->mouseOverHotspot.isEmpty())
	{
		if (cancelMouseOver(window, window->mouseOverHotspot))
		{
			hotspotId.clear();
			windowName.clear();
			window            = hitTestMiniWindow(local, hotspotId, windowName, true);
			m_hoverWindowName = windowName;
			if (!window)
				return false;
		}
	}

	if (hotspotId.isEmpty())
	{
		if (!m_tooltipHotspot.isEmpty())
			hideActiveHotspotTooltip();
		clearPendingHotspotTooltip();
		return false;
	}
	const auto initialHotspot = window->hotspots.constFind(hotspotId);
	if (initialHotspot == window->hotspots.constEnd())
		return false;
	const quint64 hotspotInstanceId = initialHotspot->instanceId;
	const bool    dragHandler =
	    !initialHotspot->moveCallback.isEmpty() || !initialHotspot->releaseCallback.isEmpty();
	setMiniWindowCallbackMousePosition(*window, local, true, dragHandler);

	int base = 0;
	switch (event->button())
	{
	case Qt::LeftButton:
		base = kMiniMouseLeft;
		break;
	case Qt::RightButton:
		base = kMiniMouseRight;
		break;
	case Qt::MiddleButton:
		base = kMiniMouseMiddle;
		break;
	default:
		break;
	}

	const int flags          = computeMiniWindowMouseFlags(event, doubleClick, base);
	window->mouseDownHotspot = hotspotId;
	window->flagsOnMouseDown =
	    flags & (kMiniMouseLeft | kMiniMouseRight | kMiniMouseDouble | kMiniMouseMiddle);
	m_capturedWindowName                    = window->name;
	m_capturedMiniWindowDragActive          = dragHandler;
	m_capturedMiniWindowPressLocal          = local;
	m_hasCapturedMiniWindowPressLocal       = true;
	m_hasPendingCapturedMiniWindowDragMove  = false;
	m_capturedMiniWindowDragMoveDrainQueued = false;
	startMiniWindowMouseCapture();
	if (dragHandler)
		synchronizeMiniWindowLayoutPolicyChange();

	const auto it = window->hotspots.find(hotspotId);
	if (it != window->hotspots.end())
	{
		const QString mouseDownCallback = it->mouseDown;
		if (!mouseDownCallback.isEmpty())
			callHotspotCallback(window, hotspotId, mouseDownCallback, flags);
		window = m_runtime->miniWindowMutable(windowName);
		if (window)
		{
			const auto refreshedHotspot = window->hotspots.find(hotspotId);
			if (refreshedHotspot != window->hotspots.end() &&
			    refreshedHotspot->instanceId == hotspotInstanceId && !refreshedHotspot->tooltip.isEmpty())
			{
				scheduleMiniWindowHotspotTooltip(*window, hotspotId, *refreshedHotspot,
				                                 formatHotspotTooltip(refreshedHotspot->tooltip), globalPos);
			}
		}
	}

	return true;
}

bool WorldView::handleMiniWindowMouseRelease(const QMouseEvent *event, const QWidget *source)
{
	if (!m_commandInteractionEnabled || !m_runtime || !m_mouseCaptured)
		return false;

	const QPoint rawLocal = mapEventToOutputStack(event->position(), source);
	MiniWindow  *pressedWindow =
	    !m_capturedWindowName.isEmpty() ? m_runtime->miniWindowMutable(m_capturedWindowName) : nullptr;
	const bool   dragCaptureActive = isMiniWindowDragCaptureActive();
	const QPoint local = dragCaptureActive
	                         ? MiniWindowUtils::constrainCapturedDragPosition(rawLocal, m_outputStack->size())
	                         : rawLocal;
	m_lastMousePos     = rawLocal;
	m_hasLastMousePos  = true;
	emit    callbackCommandUiPresentationChanged();
	QString hotspotId;
	QString windowName;
	if (m_outputStack->rect().contains(rawLocal))
		static_cast<void>(hitTestMiniWindow(rawLocal, hotspotId, windowName, true));
	const QString initialCapturedWindowName   = m_capturedWindowName;
	const auto    publishPresentationOnReturn = qScopeGuard(
	    [this, &windowName, initialCapturedWindowName]
	    {
		    if (!m_runtime)
			    return;
		    QSet<QString> names{windowName, initialCapturedWindowName, m_hoverWindowName,
			                    m_capturedWindowName};
		    names.remove(QString());
		    for (const QString &name : std::as_const(names))
			    m_runtime->publishMiniWindowPresentation(name);
	    });
	Q_UNUSED(publishPresentationOnReturn);
	if (miniWindowMouseDebugEnabled())
	{
		miniWindowMouseDebug(
		    QStringLiteral("release button=%1 local=(%2,%3) window=%4 hotspot=%5 captured=%6")
		        .arg(static_cast<int>(event->button()))
		        .arg(local.x())
		        .arg(local.y())
		        .arg(windowName.isEmpty() ? QStringLiteral("<none>") : windowName)
		        .arg(hotspotId.isEmpty() ? QStringLiteral("<none>") : hotspotId)
		        .arg(m_capturedWindowName.isEmpty() ? QStringLiteral("<none>") : m_capturedWindowName));
	}

	if (pressedWindow && m_hasPendingCapturedMiniWindowDragMove)
	{
		flushPendingCapturedMiniWindowDragMove(local);
		pressedWindow =
		    !m_capturedWindowName.isEmpty() ? m_runtime->miniWindowMutable(m_capturedWindowName) : nullptr;
		hotspotId.clear();
		windowName.clear();
		if (m_outputStack->rect().contains(rawLocal))
			static_cast<void>(hitTestMiniWindow(rawLocal, hotspotId, windowName, true));
	}
	QString previousDownHotspot;
	quint64 previousDownHotspotInstanceId = 0;
	QString pressedWindowName;
	if (pressedWindow)
	{
		setMiniWindowCallbackMousePosition(*pressedWindow, local, true, dragCaptureActive);
		pressedWindowName         = pressedWindow->name;
		previousDownHotspot       = pressedWindow->mouseDownHotspot;
		const auto pressedHotspot = pressedWindow->hotspots.constFind(previousDownHotspot);
		if (pressedHotspot != pressedWindow->hotspots.constEnd())
			previousDownHotspotInstanceId = pressedHotspot->instanceId;
		pressedWindow->mouseDownHotspot.clear();
	}

	stopMiniWindowMouseCapture();

	if (pressedWindow && !previousDownHotspot.isEmpty() && previousDownHotspotInstanceId != 0)
	{
		const int  flags = withMiniWindowModifierFlags(pressedWindow->flagsOnMouseDown);
		const auto it    = pressedWindow->hotspots.find(previousDownHotspot);
		if (it != pressedWindow->hotspots.end())
		{
			const QString releaseCallback = it->releaseCallback;
			if (!releaseCallback.isEmpty())
			{
				QScopedValueRollback constraintTarget(m_geometryConstrainedMiniWindowName,
				                                      pressedWindow->name);
				callHotspotCallback(pressedWindow, previousDownHotspot, releaseCallback, flags);
			}
			pressedWindow = m_runtime->miniWindowMutable(pressedWindowName);
			hotspotId.clear();
			windowName.clear();
			MiniWindow *const windowUnderCursor =
			    m_outputStack->rect().contains(rawLocal)
			        ? hitTestMiniWindow(rawLocal, hotspotId, windowName, true)
			        : nullptr;
			if (pressedWindow)
			{
				const auto refreshedHotspot = pressedWindow->hotspots.find(previousDownHotspot);
				if (refreshedHotspot != pressedWindow->hotspots.end() &&
				    refreshedHotspot->instanceId == previousDownHotspotInstanceId)
				{
					bool releasedOnPressedHotspot = false;
					if (windowUnderCursor && windowName == pressedWindowName &&
					    hotspotId == previousDownHotspot)
					{
						const auto hitHotspot    = windowUnderCursor->hotspots.constFind(hotspotId);
						releasedOnPressedHotspot = hitHotspot != windowUnderCursor->hotspots.constEnd() &&
						                           hitHotspot->instanceId == previousDownHotspotInstanceId;
					}
					if (releasedOnPressedHotspot)
					{
						const QString mouseUpCallback = refreshedHotspot->mouseUp;
						if (!mouseUpCallback.isEmpty())
							callHotspotCallback(pressedWindow, previousDownHotspot, mouseUpCallback, flags,
							                    (flags & kMiniMouseRight) != 0);
					}
					else
					{
						const QString cancelMouseDownCallback = refreshedHotspot->cancelMouseDown;
						if (!cancelMouseDownCallback.isEmpty())
							callHotspotCallback(pressedWindow, previousDownHotspot, cancelMouseDownCallback,
							                    flags);
					}
				}
			}
		}
	}
	static_cast<void>(clearMiniWindowMouseCaptureState());
	if (dragCaptureActive)
		synchronizeMiniWindowLayoutPolicyChange();
	if (m_outputStack->rect().contains(rawLocal))
		handleMiniWindowMouseMove(event, source);
	else
		handleMiniWindowMouseLeave(rawLocal);

	return true;
}

bool WorldView::handleMiniWindowWheel(const QWheelEvent *event, const QWidget *source) const
{
	if (!m_commandInteractionEnabled || !m_runtime || !m_outputStack)
		return false;

	const QPoint local = mapEventToOutputStack(event->position(), source);
	if (!m_outputStack->rect().contains(local))
		return false;

	QString     hotspotId;
	QString     windowName;
	MiniWindow *window = hitTestMiniWindow(local, hotspotId, windowName, true);
	if (!window || hotspotId.isEmpty())
		return false;

	const auto it = window->hotspots.find(hotspotId);
	if (it == window->hotspots.end() || it->scrollwheelCallback.isEmpty())
		return false;

	int       flags = 0;
	const int delta = event->angleDelta().y();
	if (delta < 0)
		flags |= kMiniMouseScrollBack;
	flags |= (qAbs(delta) << 16);
	const QString scrollwheelCallback = it->scrollwheelCallback;
	callHotspotCallback(window, hotspotId, scrollwheelCallback, withMiniWindowModifierFlags(flags));
	return true;
}

void WorldView::applyRuntimeSettings()
{
	applyRuntimeSettingsWithPolicy(true);
}

void WorldView::applyRuntimeSettingsWithoutOutputRebuild()
{
	applyRuntimeSettingsWithPolicy(false);
}

void WorldView::applyNumericWorldOptionPresentation(const WorldNumericOptionBinding binding,
                                                    const long long                 value)
{
	using enum WorldNumericOptionBinding;
	const bool enabled = value != 0;
	switch (binding)
	{
	case AlternativeInverse:
		m_alternativeInverse = enabled;
		break;
	case AltArrowRecallsPartial:
		m_altArrowRecallsPartial = enabled;
		break;
	case AlwaysRecordCommandHistory:
		m_alwaysRecordCommandHistory = enabled;
		break;
	case ArrowsChangeHistory:
		m_arrowsChangeHistory = enabled;
		break;
	case ArrowKeysWrap:
		m_arrowKeysWrap = enabled;
		break;
	case ArrowRecallsPartial:
		m_arrowRecallsPartial = enabled;
		break;
	case AutoPause:
		m_autoPause = enabled;
		if (!enabled)
			setScrollbackSplitActive(false);
		break;
	case AutoRepeat:
		m_autoRepeat = enabled;
		break;
	case AutoResizeCommandWindow:
		m_autoResizeCommandWindow = enabled;
		updateInputHeight();
		break;
	case AutoResizeMaximumLines:
		m_autoResizeMaximumLines = static_cast<int>(value);
		updateInputHeight();
		break;
	case AutoResizeMinimumLines:
		m_autoResizeMinimumLines = static_cast<int>(value);
		updateInputHeight();
		break;
	case ConfirmBeforeReplacingTyping:
		m_confirmBeforeReplacingTyping = enabled;
		break;
	case ConfirmOnPaste:
		m_confirmOnPaste = enabled;
		break;
	case CtrlBackspaceDeletesLastWord:
		m_ctrlBackspaceDeletesLastWord = enabled;
		break;
	case CtrlNGoesToNextCommand:
		m_ctrlNGoesToNextCommand = enabled;
		break;
	case CtrlPGoesToPreviousCommand:
		m_ctrlPGoesToPreviousCommand = enabled;
		break;
	case CtrlZGoesToEndOfBuffer:
		m_ctrlZGoesToEndOfBuffer = enabled;
		break;
	case DisplayMyInput:
		m_displayMyInput = enabled;
		break;
	case DoubleClickInserts:
		m_doubleClickInserts = enabled;
		break;
	case DoubleClickSends:
		m_doubleClickSends = enabled;
		break;
	case EchoForceTerminatesPartialPrompts:
		m_echoForceTerminatesPartialPrompts = enabled;
		break;
	case EscapeDeletesInput:
		m_escapeDeletesInput = enabled;
		break;
	case FadeOutputAfterSeconds:
		m_fadeOutputBufferAfterSeconds = static_cast<int>(value);
		updateFadeEnabledState();
		break;
	case FadeOutputOpacityPercent:
		m_fadeOutputOpacityPercent = static_cast<int>(value);
		updateFadeEnabledState();
		break;
	case FadeOutputSeconds:
		m_fadeOutputSeconds = static_cast<int>(value);
		updateFadeEnabledState();
		break;
	case HistoryLines:
		applyHistoryLimit(static_cast<int>(value));
		break;
	case HyperlinkAddsToCommandHistory:
		m_hyperlinkAddsToCommandHistory = enabled;
		break;
	case HyperlinkColour:
		if (m_runtime)
			m_hyperlinkColour =
			    parseColor(m_runtime->worldAttributes().value(QStringLiteral("hyperlink_colour")));
		break;
	case KeepCommandsOnSameLine:
		m_keepCommandsOnSameLine = enabled;
		break;
	case KeepPauseAtBottom:
		m_keepPauseAtBottom = enabled;
		break;
	case LineInformation:
		m_lineInformation = enabled;
		break;
	case LineSpacing:
		m_lineSpacing = static_cast<int>(value);
		break;
	case LowerCaseTabCompletion:
		m_lowerCaseTabCompletion = enabled;
		break;
	case NoEchoOff:
		m_noEchoOff = enabled;
		if (enabled)
			m_noEcho = false;
		break;
	case PartialSaveCharacterThreshold:
		m_partialSaveCharacterThreshold = static_cast<int>(value);
		break;
	case PixelOffset:
		m_inputPixelOffset = static_cast<int>(value);
		break;
	case SaveDeletedCommand:
		m_saveDeletedCommand = enabled;
		break;
	case ShowBold:
		m_showBold = enabled;
		break;
	case ShowItalic:
		m_showItalic = enabled;
		break;
	case ShowUnderline:
		m_showUnderline = enabled;
		break;
	case SplitViewLivePaneRatio:
	{
		const int ratio =
		    static_cast<int>(qBound(static_cast<long long>(QMudSplitView::kMinimumLivePaneRatio), value,
			                        static_cast<long long>(QMudSplitView::kMaximumLivePaneRatio)));
		const bool ratioChanged       = m_splitViewLivePaneRatio != ratio;
		m_splitViewLivePaneRatio      = ratio;
		m_splitViewLivePaneRatioDirty = false;
		if (ratioChanged)
		{
			applyScrollbackSplitRatio();
		}
		break;
	}
	case TabCompletionExcludesSymbolPrefix:
		setTabCompletionExcludesSymbolPrefix(enabled);
		break;
	case TabCompletionExcludesSymbolSuffix:
		setTabCompletionExcludesSymbolSuffix(enabled);
		break;
	case TabCompletionLines:
		m_tabCompletionLines = static_cast<int>(value);
		break;
	case TabCompletionSpace:
		m_tabCompletionSpace = enabled;
		break;
	case UnderlineHyperlinks:
		m_underlineHyperlinks = enabled;
		break;
	case UseCustomLinkColour:
		m_useCustomLinkColour = enabled;
		break;
	case WrapColumn:
		m_wrapColumn = static_cast<int>(value);
		applyOutputWrapRuntimeSettings();
		updateWrapMargin();
		break;
	case WrapInput:
		m_wrapInput = enabled;
		break;
	case InputBackgroundColour:
	case InputTextColour:
	case InputFont:
	case OutputFont:
	case OutputWrap:
	case TimestampColours:
		break;
	default:
		return;
	}

	if (binding == InputBackgroundColour || binding == InputTextColour)
		applyInputPaletteRuntimeSettings();
	else if (binding == InputFont)
		applyInputFontRuntimeSettings();
	else if (binding == OutputFont)
	{
		applyOutputFontRuntimeSettings();
		if (m_runtime)
			restoreOutputFromPersistedLines(m_runtime->lines());
	}
	else if (binding == OutputWrap)
	{
		applyOutputWrapRuntimeSettings();
		updateWrapMargin();
	}
	else if (binding == TimestampColours)
	{
		refreshTimestampRenderSettings();
		if (m_runtime)
			restoreOutputFromPersistedLines(m_runtime->lines());
	}

	if (binding == WrapColumn || binding == OutputWrap)
		synchronizeNativeOutputLayoutForPresentationChange();

	if (binding == AlternativeInverse && m_runtime)
		restoreOutputFromPersistedLines(m_runtime->lines());
	else if (binding == UnderlineHyperlinks || binding == UseCustomLinkColour)
		synchronizeNativeOutputLayoutForPresentationChange();
}

void WorldView::applyNumericWorldOptionFlagsPresentation(const QString &key, const int flags,
                                                         const WorldNumericOptionBinding binding)
{
	bool rebuiltOutput = binding == WorldNumericOptionBinding::OutputFont ||
	                     binding == WorldNumericOptionBinding::TimestampColours;
	if (flags & OPT_FIX_INPUT_WRAP)
		updateInputWrap();
	if (flags & OPT_FIX_TOOLTIP_START)
		applyTooltipStartTimeRuntimeSetting();
	if (flags & OPT_FIX_TOOLTIP_VISIBLE)
		applyTooltipVisibleTimeRuntimeSetting();
	if (flags & OPT_UPDATE_INPUT_FONT)
		applyInputFontRuntimeSettings();
	if (flags & OPT_UPDATE_OUTPUT_FONT)
	{
		applyOutputFontRuntimeSettings();
		if (m_runtime)
			restoreOutputFromPersistedLines(m_runtime->lines());
		rebuiltOutput = true;
	}
	if ((flags & OPT_UPDATE_VIEWS) && !rebuiltOutput)
		synchronizeNativeOutputLayoutForPresentationChange();

	if (m_hasRuntimeSettingsSnapshot && m_runtime && runtimeSettingsAttributeKeys().contains(key))
		m_lastRuntimeSettingsAttributes.insert(key, m_runtime->worldAttributes().value(key));
}

void WorldView::applyAlphaWorldOptionPresentation(const QString &key, const int flags)
{
	bool rebuiltOutput = false;
	if (flags & OPT_UPDATE_INPUT_FONT)
		applyInputFontRuntimeSettings();
	if (flags & OPT_UPDATE_OUTPUT_FONT)
	{
		applyOutputFontRuntimeSettings();
		if (m_runtime)
			restoreOutputFromPersistedLines(m_runtime->lines());
		rebuiltOutput = true;
	}
	if ((flags & OPT_UPDATE_VIEWS) && !rebuiltOutput)
	{
		const bool timestampChanged = key == QStringLiteral("timestamp_input") ||
		                              key == QStringLiteral("timestamp_notes") ||
		                              key == QStringLiteral("timestamp_output");
		if (timestampChanged)
		{
			refreshTimestampRenderSettings();
			if (m_runtime)
				restoreOutputFromPersistedLines(m_runtime->lines());
		}
		else
		{
			requestNativeOutputRepaint();
		}
	}

	if (m_hasRuntimeSettingsSnapshot && m_runtime)
	{
		if (runtimeSettingsAttributeKeys().contains(key))
			m_lastRuntimeSettingsAttributes.insert(key, m_runtime->worldAttributes().value(key));
		if (runtimeSettingsMultilineAttributeKeys().contains(key))
		{
			m_lastRuntimeSettingsMultilineAttributes.insert(key,
			                                                m_runtime->worldMultilineAttributes().value(key));
		}
	}
}

void WorldView::resetRuntimeSettingsSnapshot()
{
	m_hasRuntimeSettingsSnapshot = false;
	m_lastRuntimeSettingsAttributes.clear();
	m_lastRuntimeSettingsMultilineAttributes.clear();
	m_lastRuntimeDefaultFontSnapshot = RuntimeDefaultFontSnapshot{};
	m_outputTimestampRenderSettings  = {};
	m_inputTimestampRenderSettings   = {};
	m_notesTimestampRenderSettings   = {};
}

void WorldView::applyRuntimeSettingsWithPolicy(const bool allowRebuild)
{
	if (!m_runtime)
		return;

	const QMap<QString, QString> &attrs          = m_runtime->worldAttributes();
	const QMap<QString, QString> &multilineAttrs = m_runtime->worldMultilineAttributes();

	RuntimeDefaultFontSnapshot    currentDefaultFontSnapshot;
	if (const AppController *app = AppController::instance())
	{
		currentDefaultFontSnapshot.inputFontName =
		    app->getGlobalOption(QStringLiteral("DefaultInputFont")).toString();
		currentDefaultFontSnapshot.inputFontHeight =
		    app->getGlobalOption(QStringLiteral("DefaultInputFontHeight")).toInt();
		currentDefaultFontSnapshot.inputFontWeight =
		    app->getGlobalOption(QStringLiteral("DefaultInputFontWeight")).toInt();
		currentDefaultFontSnapshot.inputFontItalic =
		    app->getGlobalOption(QStringLiteral("DefaultInputFontItalic")).toInt();
		currentDefaultFontSnapshot.inputFontCharset =
		    app->getGlobalOption(QStringLiteral("DefaultInputFontCharset")).toInt();
		currentDefaultFontSnapshot.outputFontName =
		    app->getGlobalOption(QStringLiteral("DefaultOutputFont")).toString();
		currentDefaultFontSnapshot.outputFontHeight =
		    app->getGlobalOption(QStringLiteral("DefaultOutputFontHeight")).toInt();
		currentDefaultFontSnapshot.outputFontCharset =
		    app->getGlobalOption(QStringLiteral("DefaultOutputFontCharset")).toInt();
	}

	QSet<QString> changedViewAttributeKeys;
	QSet<QString> changedViewMultilineKeys;
	if (m_hasRuntimeSettingsSnapshot)
	{
		changedViewAttributeKeys =
		    changedRuntimeSettingsAttributeKeys(m_lastRuntimeSettingsAttributes, attrs);
		changedViewMultilineKeys = changedRuntimeSettingsMultilineAttributeKeys(
		    m_lastRuntimeSettingsMultilineAttributes, multilineAttrs, m_lastRuntimeSettingsAttributes, attrs);
	}
	else
	{
		changedViewAttributeKeys = runtimeSettingsAttributeKeys();
		changedViewMultilineKeys = runtimeSettingsMultilineAttributeKeys();
	}

	if (m_hasRuntimeSettingsSnapshot)
	{
		const bool useDefaultInputFont =
		    isEnabledFlagValue(attrs.value(QStringLiteral("use_default_input_font")));
		const bool useDefaultOutputFont =
		    isEnabledFlagValue(attrs.value(QStringLiteral("use_default_output_font")));

		const bool defaultInputFontChanged =
		    currentDefaultFontSnapshot.inputFontName != m_lastRuntimeDefaultFontSnapshot.inputFontName ||
		    currentDefaultFontSnapshot.inputFontHeight != m_lastRuntimeDefaultFontSnapshot.inputFontHeight ||
		    currentDefaultFontSnapshot.inputFontWeight != m_lastRuntimeDefaultFontSnapshot.inputFontWeight ||
		    currentDefaultFontSnapshot.inputFontItalic != m_lastRuntimeDefaultFontSnapshot.inputFontItalic ||
		    currentDefaultFontSnapshot.inputFontCharset != m_lastRuntimeDefaultFontSnapshot.inputFontCharset;
		const bool defaultOutputFontChanged =
		    currentDefaultFontSnapshot.outputFontName != m_lastRuntimeDefaultFontSnapshot.outputFontName ||
		    currentDefaultFontSnapshot.outputFontHeight !=
		        m_lastRuntimeDefaultFontSnapshot.outputFontHeight ||
		    currentDefaultFontSnapshot.outputFontCharset !=
		        m_lastRuntimeDefaultFontSnapshot.outputFontCharset;

		if (useDefaultInputFont && defaultInputFontChanged)
		{
			changedViewAttributeKeys.insert(QStringLiteral("input_font_name"));
			changedViewAttributeKeys.insert(QStringLiteral("input_font_height"));
			changedViewAttributeKeys.insert(QStringLiteral("input_font_weight"));
			changedViewAttributeKeys.insert(QStringLiteral("input_font_italic"));
			changedViewAttributeKeys.insert(QStringLiteral("input_font_charset"));
		}
		if (useDefaultOutputFont && defaultOutputFontChanged)
		{
			changedViewAttributeKeys.insert(QStringLiteral("output_font_name"));
			changedViewAttributeKeys.insert(QStringLiteral("output_font_height"));
			changedViewAttributeKeys.insert(QStringLiteral("output_font_charset"));
		}
	}

	const bool transformsSharedRenderModel = m_commandInteractionEnabled || !m_runtime->view();
	const bool needsFullRebuild =
	    allowRebuild && transformsSharedRenderModel &&
	    runtimeSettingsNeedFullRebuild(changedViewAttributeKeys, changedViewMultilineKeys);
	const bool refreshSplitRatio =
	    changedViewAttributeKeys.contains(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName));
	applyRuntimeSettingsImpl(needsFullRebuild, refreshSplitRatio);

	m_lastRuntimeSettingsAttributes.clear();
	for (const QString &key : runtimeSettingsAttributeKeys())
		m_lastRuntimeSettingsAttributes.insert(key, attrs.value(key));

	m_lastRuntimeSettingsMultilineAttributes.clear();
	for (const QString &key : runtimeSettingsMultilineAttributeKeys())
		m_lastRuntimeSettingsMultilineAttributes.insert(key, multilineAttrs.value(key));

	m_lastRuntimeDefaultFontSnapshot = currentDefaultFontSnapshot;
	m_hasRuntimeSettingsSnapshot     = true;
}

void WorldView::applyRuntimeSettingsImpl(const bool rebuildOutput, const bool refreshSplitRatio)
{
	if (!m_runtime)
		return;
	if (rebuildOutput && traceOutputBackfillEnabled())
	{
		qInfo().noquote() << QStringLiteral("[OutputBackfill] applyRuntimeSettings requests rebuild world=%1")
		                         .arg(traceWorldName(m_runtime));
	}

	const QMap<QString, QString> &attrs          = m_runtime->worldAttributes();
	const QMap<QString, QString> &multilineAttrs = m_runtime->worldMultilineAttributes();
	bool                          lineSpacingOk  = false;
	int lineSpacing = attrs.value(QStringLiteral("line_spacing")).toInt(&lineSpacingOk);
	if (!lineSpacingOk || lineSpacing < 0)
		lineSpacing = 0;
	m_lineSpacing = lineSpacing;
	applyOutputFontRuntimeSettings();
	applyInputFontRuntimeSettings();

	applyInputPaletteRuntimeSettings();

	if (m_output)
	{
		QPalette       palette      = m_output->palette();
		const QColor   outputBack   = parseColor(attrs.value(QStringLiteral("output_background_colour")));
		const QColor   outputText   = parseColor(attrs.value(QStringLiteral("output_text_colour")));
		constexpr QRgb fallbackBack = qRgb(0, 0, 0);
		constexpr QRgb fallbackText = qRgb(192, 192, 192);
		QColor         resolvedBack = outputBack;
		if (!resolvedBack.isValid() && m_runtime && m_runtime->backgroundColour() != 0)
		{
			const long colour = m_runtime->backgroundColour();
			const int  r      = static_cast<int>(colour & 0xFF);
			const int  g      = static_cast<int>((colour >> 8) & 0xFF);
			const int  b      = static_cast<int>((colour >> 16) & 0xFF);
			resolvedBack      = QColor(r, g, b);
		}
		m_outputBackground = resolvedBack.isValid() ? resolvedBack : QColor::fromRgb(fallbackBack);
		m_outputTextColour = outputText.isValid() ? outputText : QColor::fromRgb(fallbackText);
		palette.setColor(QPalette::Base, Qt::transparent);
		palette.setColor(QPalette::Window, Qt::transparent);
		palette.setColor(QPalette::Text, m_outputTextColour);
		m_output->setAutoFillBackground(false);
		m_output->setPalette(palette);
		m_output->viewport()->setAutoFillBackground(false);
		m_output->setStyleSheet(QStringLiteral("background: transparent;"));
		if (m_liveOutput)
		{
			m_liveOutput->setAutoFillBackground(false);
			m_liveOutput->setPalette(palette);
			m_liveOutput->viewport()->setAutoFillBackground(false);
			m_liveOutput->setStyleSheet(QStringLiteral("background: transparent;"));
		}
		requestNativeOutputRepaint();
	}
	refreshTimestampRenderSettings();
	syncOutputTextVisibilityForNativeCanvas();

	applyOutputWrapRuntimeSettings();

	const QString wrapInput = attrs.value(QStringLiteral("wrap_input"));
	const auto    isEnabled = [](const QString &value)
	{
		return value.compare(QStringLiteral("y"), Qt::CaseInsensitive) == 0 || value == QStringLiteral("1") ||
		       value.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
	};
	const auto isDisabled = [](const QString &value)
	{
		return value.compare(QStringLiteral("n"), Qt::CaseInsensitive) == 0 || value == QStringLiteral("0") ||
		       value.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0;
	};
	m_wrapInput                      = isEnabled(wrapInput);
	const QString showBold           = attrs.value(QStringLiteral("show_bold"));
	m_showBold                       = !isDisabled(showBold);
	const QString showItalic         = attrs.value(QStringLiteral("show_italic"));
	m_showItalic                     = !isDisabled(showItalic);
	const QString showUnderline      = attrs.value(QStringLiteral("show_underline"));
	m_showUnderline                  = !isDisabled(showUnderline);
	const QString alternativeInverse = attrs.value(QStringLiteral("alternative_inverse"));
	m_alternativeInverse             = isEnabled(alternativeInverse);
	bool fadeAfterOk                 = false;
	bool fadeOpacityOk               = false;
	bool fadeSecondsOk               = false;
	int  fadeAfter   = attrs.value(QStringLiteral("fade_output_buffer_after_seconds")).toInt(&fadeAfterOk);
	int  fadeOpacity = attrs.value(QStringLiteral("fade_output_opacity_percent")).toInt(&fadeOpacityOk);
	int  fadeSeconds = attrs.value(QStringLiteral("fade_output_seconds")).toInt(&fadeSecondsOk);
	if (!fadeAfterOk || fadeAfter < 0)
		fadeAfter = 0;
	if (!fadeOpacityOk)
		fadeOpacity = 100;
	fadeOpacity = qBound(0, fadeOpacity, 100);
	if (!fadeSecondsOk || fadeSeconds <= 0)
		fadeSeconds = 1;
	m_fadeOutputBufferAfterSeconds = fadeAfter;
	m_fadeOutputOpacityPercent     = fadeOpacity;
	m_fadeOutputSeconds            = fadeSeconds;
	updateFadeEnabledState();
	m_inputPixelOffset = attrs.value(QStringLiteral("pixel_offset")).toInt();

	const QString displayInput    = attrs.value(QStringLiteral("display_my_input"));
	m_displayMyInput              = isEnabled(displayInput);
	const QString lineInformation = attrs.value(QStringLiteral("line_information"));
	m_lineInformation             = isEnabled(lineInformation);

	const QString escapeDeletes = attrs.value(QStringLiteral("escape_deletes_input"));
	m_escapeDeletesInput        = isEnabled(escapeDeletes);
	const QString saveDeleted   = attrs.value(QStringLiteral("save_deleted_command"));
	m_saveDeletedCommand        = isEnabled(saveDeleted);
	bool partialSaveThresholdOk = false;
	int  partialSaveThreshold =
	    attrs.value(QStringLiteral("partial_save_character_threshold")).toInt(&partialSaveThresholdOk);
	if (!partialSaveThresholdOk)
		partialSaveThreshold = 10;
	m_partialSaveCharacterThreshold      = qBound(0, partialSaveThreshold, 200);
	const QString confirmPaste           = attrs.value(QStringLiteral("confirm_on_paste"));
	m_confirmOnPaste                     = isEnabled(confirmPaste);
	const QString ctrlBackspace          = attrs.value(QStringLiteral("ctrl_backspace_deletes_last_word"));
	m_ctrlBackspaceDeletesLastWord       = isEnabled(ctrlBackspace);
	const QString arrowsHistory          = attrs.value(QStringLiteral("arrows_change_history"));
	m_arrowsChangeHistory                = isEnabled(arrowsHistory);
	const QString arrowWrap              = attrs.value(QStringLiteral("arrow_keys_wrap"));
	m_arrowKeysWrap                      = isEnabled(arrowWrap);
	const QString arrowPartial           = attrs.value(QStringLiteral("arrow_recalls_partial"));
	m_arrowRecallsPartial                = isEnabled(arrowPartial);
	const QString altArrowPartial        = attrs.value(QStringLiteral("alt_arrow_recalls_partial"));
	m_altArrowRecallsPartial             = isEnabled(altArrowPartial);
	const QString ctrlZToEnd             = attrs.value(QStringLiteral("ctrl_z_goes_to_end_of_buffer"));
	m_ctrlZGoesToEndOfBuffer             = isEnabled(ctrlZToEnd);
	const QString ctrlPToPrev            = attrs.value(QStringLiteral("ctrl_p_goes_to_previous_command"));
	m_ctrlPGoesToPreviousCommand         = isEnabled(ctrlPToPrev);
	const QString ctrlNToNext            = attrs.value(QStringLiteral("ctrl_n_goes_to_next_command"));
	m_ctrlNGoesToNextCommand             = isEnabled(ctrlNToNext);
	const QString confirmReplace         = attrs.value(QStringLiteral("confirm_before_replacing_typing"));
	m_confirmBeforeReplacingTyping       = isEnabled(confirmReplace);
	const QString doubleClickInserts     = attrs.value(QStringLiteral("double_click_inserts"));
	m_doubleClickInserts                 = isEnabled(doubleClickInserts);
	const QString doubleClickSends       = attrs.value(QStringLiteral("double_click_sends"));
	m_doubleClickSends                   = isEnabled(doubleClickSends);
	const QString autoRepeat             = attrs.value(QStringLiteral("auto_repeat"));
	m_autoRepeat                         = isEnabled(autoRepeat);
	const QString lowerCaseTabCompletion = attrs.value(QStringLiteral("lower_case_tab_completion"));
	m_lowerCaseTabCompletion             = isEnabled(lowerCaseTabCompletion);
	const QString tabCompletionExcludesSymbolPrefix =
	    attrs.value(QStringLiteral("tab_completion_excludes_symbol_prefix"), QStringLiteral("1"));
	m_tabCompletionExcludesSymbolPrefix = isEnabled(tabCompletionExcludesSymbolPrefix);
	const QString tabCompletionExcludesSymbolSuffix =
	    attrs.value(QStringLiteral("tab_completion_excludes_symbol_suffix"), QStringLiteral("1"));
	m_tabCompletionExcludesSymbolSuffix = isEnabled(tabCompletionExcludesSymbolSuffix);
	const QString tabCompletionSpace    = attrs.value(QStringLiteral("tab_completion_space"));
	m_tabCompletionSpace                = isEnabled(tabCompletionSpace);
	bool tabLinesOk                     = false;
	int  tabLines = attrs.value(QStringLiteral("tab_completion_lines")).toInt(&tabLinesOk);
	if (!tabLinesOk || tabLines < 1)
		tabLines = 200;
	m_tabCompletionLines    = tabLines;
	m_tabCompletionDefaults = multilineAttrs.value(QStringLiteral("tab_completion_defaults"));
	if (m_tabCompletionDefaults.isEmpty())
		m_tabCompletionDefaults = attrs.value(QStringLiteral("tab_completion_defaults"));
	const QString autoResize  = attrs.value(QStringLiteral("auto_resize_command_window"));
	m_autoResizeCommandWindow = isEnabled(autoResize);
	bool minOk                = false;
	bool maxOk                = false;
	int  minLines             = attrs.value(QStringLiteral("auto_resize_minimum_lines")).toInt(&minOk);
	int  maxLines             = attrs.value(QStringLiteral("auto_resize_maximum_lines")).toInt(&maxOk);
	if (!minOk || minLines <= 0)
		minLines = 1;
	if (!maxOk || maxLines <= 0)
		maxLines = 20;
	m_autoResizeMinimumLines   = minLines;
	m_autoResizeMaximumLines   = maxLines;
	const QString keepCommands = attrs.value(QStringLiteral("keep_commands_on_same_line"));
	m_keepCommandsOnSameLine   = isEnabled(keepCommands);
	const QString noEchoOff    = attrs.value(QStringLiteral("no_echo_off"));
	m_noEchoOff                = isEnabled(noEchoOff);
	const QString forceTerminatePrompts =
	    attrs.value(QStringLiteral("echo_force_terminates_partial_prompts"));
	m_echoForceTerminatesPartialPrompts = isEnabled(forceTerminatePrompts);
	const QString alwaysRecord          = attrs.value(QStringLiteral("always_record_command_history"));
	m_alwaysRecordCommandHistory        = isEnabled(alwaysRecord);
	const QString hyperlinkHistory      = attrs.value(QStringLiteral("hyperlink_adds_to_command_history"));
	m_hyperlinkAddsToCommandHistory     = isEnabled(hyperlinkHistory);
	const bool    previousUseCustomLinkColour = m_useCustomLinkColour;
	const bool    previousUnderlineHyperlinks = m_underlineHyperlinks;
	const QColor  previousHyperlinkColour     = m_hyperlinkColour;
	const QString useCustomLink               = attrs.value(QStringLiteral("use_custom_link_colour"));
	m_useCustomLinkColour                     = isEnabled(useCustomLink);
	const QString underlineLinks              = attrs.value(QStringLiteral("underline_hyperlinks"));
	m_underlineHyperlinks                     = isEnabled(underlineLinks);
	const QColor linkColour                   = parseColor(attrs.value(QStringLiteral("hyperlink_colour")));
	if (linkColour.isValid())
		m_hyperlinkColour = linkColour;
	const bool hyperlinkPresentationChanged = previousUseCustomLinkColour != m_useCustomLinkColour ||
	                                          previousUnderlineHyperlinks != m_underlineHyperlinks ||
	                                          previousHyperlinkColour != m_hyperlinkColour;
	if (m_noEchoOff)
		m_noEcho = false;
	applyHistoryLimit(attrs.value(QStringLiteral("history_lines")).toInt());
	if (refreshSplitRatio)
	{
		bool      splitRatioOk = false;
		const int splitRatio =
		    attrs.value(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName)).toInt(&splitRatioOk);
		m_splitViewLivePaneRatio = splitRatioOk ? qBound(QMudSplitView::kMinimumLivePaneRatio, splitRatio,
		                                                 QMudSplitView::kMaximumLivePaneRatio)
		                                        : QMudSplitView::kDefaultLivePaneRatio;
		m_splitViewLivePaneRatioDirty = false;
		applyScrollbackSplitRatio();
	}
	// Runtime output renders from native line state only.
	if (hyperlinkPresentationChanged)
		requestNativeOutputRepaint();

	m_autoPause                  = false;
	m_keepPauseAtBottom          = false;
	const QString autoPauseValue = attrs.value(QStringLiteral("auto_pause"));
	if (!autoPauseValue.isEmpty())
		m_autoPause = isEnabled(autoPauseValue);
	if (!m_autoPause)
		setScrollbackSplitActive(false);
	const QString keepPauseValue = attrs.value(QStringLiteral("keep_pause_at_bottom"));
	if (!keepPauseValue.isEmpty())
		m_keepPauseAtBottom = isEnabled(keepPauseValue);
	if (rebuildOutput)
		stopIncrementalHyperlinkRestyle();
	if (rebuildOutput && m_scrollbackSplitActive)
	{
		setScrollbackSplitActive(false);
		scrollViewToEnd(m_output);
	}
	if (m_runtime && rebuildOutput)
		restoreOutputFromPersistedLines(m_runtime->lines());
	else if (m_runtime && !rebuildOutput)
	{
		if (m_commandInteractionEnabled || !m_runtime->view())
		{
			// Pin only stable runtime-backed lines; do not snapshot transient
			// native partial-output overlay content into the persisted cache.
			static_cast<void>(nativeOutputRenderLines());
			m_nativeRenderModel->m_nativeRenderLineCacheValid  = true;
			m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::RuntimePinned;
		}
		synchronizeNativeOutputLayoutForPresentationChange();
	}
	else if (!rebuildOutput)
	{
		m_nativeRenderModel->m_nativeRenderLineCacheSource = NativeRenderCacheSource::Standalone;
		m_nativeRenderModel->m_nativeRenderLineCacheValid  = false;
	}

	updateWrapMargin();
	updateInputWrap();
	updateInputHeight();
	applyDefaultInputHeight(false);
}

void WorldView::applyOutputFontRuntimeSettings() const
{
	if (!m_runtime || !m_output)
		return;

	const QMap<QString, QString> &attrs    = m_runtime->worldAttributes();
	const QString                 fontName = attrs.value(QStringLiteral("output_font_name"));
	const int                     height   = attrs.value(QStringLiteral("output_font_height")).toInt();
	const int                     weight   = attrs.value(QStringLiteral("output_font_weight")).toInt();
	const int                     charset  = attrs.value(QStringLiteral("output_font_charset")).toInt();
	const bool useDefault = isEnabledFlagValue(attrs.value(QStringLiteral("use_default_output_font")));

	QFont      font = m_output->font();
	if (useDefault)
	{
		QString defaultFamily;
		int     defaultHeight  = 9;
		int     defaultCharset = 1;
		if (const AppController *app = AppController::instance())
		{
			defaultFamily  = app->getGlobalOption(QStringLiteral("DefaultOutputFont")).toString().trimmed();
			defaultHeight  = app->getGlobalOption(QStringLiteral("DefaultOutputFontHeight")).toInt();
			defaultCharset = app->getGlobalOption(QStringLiteral("DefaultOutputFontCharset")).toInt();
		}
		font                          = qmudPreferredMonospaceFont(defaultFamily, defaultHeight);
		const QString preferredFamily = defaultFamily.isEmpty() ? font.family() : defaultFamily;
		if (const QString charsetFamily = qmudFamilyForCharset(preferredFamily, defaultCharset);
		    !charsetFamily.isEmpty())
		{
			qmudApplyMonospaceFallback(font, charsetFamily);
		}
		font.setWeight(mapFontWeight(400));
		font.setItalic(false);
	}
	else if (!fontName.isEmpty() || height > 0 || weight > 0)
	{
		if (!fontName.isEmpty())
			qmudApplyMonospaceFallback(font, fontName);
		const QString preferredFamily = fontName.isEmpty() ? font.family() : fontName;
		if (const QString charsetFamily = qmudFamilyForCharset(preferredFamily, charset);
		    !charsetFamily.isEmpty())
		{
			qmudApplyMonospaceFallback(font, charsetFamily);
		}
		if (height > 0)
			font.setPointSize(height);
		if (weight > 0)
			font.setWeight(mapFontWeight(weight));
	}

	m_output->setFont(font);
	if (m_liveOutput)
		m_liveOutput->setFont(font);
	syncOutputScrollSingleStep();
	const QFontMetrics metrics(font);
	if (m_commandInteractionEnabled)
		m_runtime->setOutputFontMetrics(metrics.height(), metrics.horizontalAdvance(QLatin1Char('M')));
	if (m_commandInteractionEnabled && m_runtime->view() == this)
		m_runtime->refreshNawsWindowSize();
}

void WorldView::applyHistoryLimit(const int limit)
{
	m_historyLimit = qMax(0, limit);
	if (m_historyLimit <= 0 || m_history.size() <= m_historyLimit)
		return;

	m_history.remove(0, m_history.size() - m_historyLimit);
	resetHistoryTraversal();
	if (m_commandHistoryFind)
	{
		m_commandHistoryFind->currentLine = 0;
		m_commandHistoryFind->again       = false;
	}
}

void WorldView::applyInputFontRuntimeSettings() const
{
	if (!m_runtime || !m_input)
		return;

	const QMap<QString, QString> &attrs    = m_runtime->worldAttributes();
	const QString                 fontName = attrs.value(QStringLiteral("input_font_name"));
	const int                     height   = attrs.value(QStringLiteral("input_font_height")).toInt();
	const int                     weight   = attrs.value(QStringLiteral("input_font_weight")).toInt();
	const int                     italic   = attrs.value(QStringLiteral("input_font_italic")).toInt();
	const int                     charset  = attrs.value(QStringLiteral("input_font_charset")).toInt();
	const bool useDefault = isEnabledFlagValue(attrs.value(QStringLiteral("use_default_input_font")));

	QFont      font = m_input->font();
	if (useDefault)
	{
		QString defaultFamily;
		int     defaultHeight  = 9;
		int     defaultWeight  = 400;
		int     defaultItalic  = 0;
		int     defaultCharset = 1;
		if (const AppController *app = AppController::instance())
		{
			defaultFamily  = app->getGlobalOption(QStringLiteral("DefaultInputFont")).toString().trimmed();
			defaultHeight  = app->getGlobalOption(QStringLiteral("DefaultInputFontHeight")).toInt();
			defaultWeight  = app->getGlobalOption(QStringLiteral("DefaultInputFontWeight")).toInt();
			defaultItalic  = app->getGlobalOption(QStringLiteral("DefaultInputFontItalic")).toInt();
			defaultCharset = app->getGlobalOption(QStringLiteral("DefaultInputFontCharset")).toInt();
		}
		font                          = qmudPreferredMonospaceFont(defaultFamily, defaultHeight);
		const QString preferredFamily = defaultFamily.isEmpty() ? font.family() : defaultFamily;
		if (const QString charsetFamily = qmudFamilyForCharset(preferredFamily, defaultCharset);
		    !charsetFamily.isEmpty())
		{
			qmudApplyMonospaceFallback(font, charsetFamily);
		}
		if (defaultWeight > 0)
			font.setWeight(mapFontWeight(defaultWeight));
		font.setItalic(defaultItalic != 0);
	}
	else if (!fontName.isEmpty() || height > 0 || weight > 0 || italic != 0)
	{
		if (!fontName.isEmpty())
			qmudApplyMonospaceFallback(font, fontName);
		const QString preferredFamily = fontName.isEmpty() ? font.family() : fontName;
		if (const QString charsetFamily = qmudFamilyForCharset(preferredFamily, charset);
		    !charsetFamily.isEmpty())
		{
			qmudApplyMonospaceFallback(font, charsetFamily);
		}
		if (height > 0)
			font.setPointSize(height);
		if (weight > 0)
			font.setWeight(mapFontWeight(weight));
		font.setItalic(italic != 0);
	}

	m_input->setFont(font);
	const QFontMetrics metrics(font);
	if (m_commandInteractionEnabled)
		m_runtime->setInputFontMetrics(metrics.height(), metrics.horizontalAdvance(QLatin1Char('M')));
	updateInputWrap();
	updateInputHeight();
}

void WorldView::applyOutputWrapRuntimeSettings()
{
	if (!m_runtime || !m_output)
		return;

	const QMap<QString, QString> &attrs = m_runtime->worldAttributes();
	m_wrapColumn                        = attrs.value(QStringLiteral("wrap_column")).toInt();
	const bool wrapOutput               = isEnabledFlagValue(attrs.value(QStringLiteral("wrap")));
	const auto wrapMode =
	    wrapOutput && m_runtime->isNawsNegotiated() ? WrapTextBrowser::WidgetWidth : WrapTextBrowser::NoWrap;
	m_output->setLineWrapMode(wrapMode);
	m_output->setViewportMarginsPublic(0, 0, 0, 0);
	if (m_liveOutput)
	{
		m_liveOutput->setLineWrapMode(wrapMode);
		m_liveOutput->setViewportMarginsPublic(0, 0, 0, 0);
	}
}

void WorldView::applyNawsNegotiationPresentation()
{
	applyOutputWrapRuntimeSettings();
	synchronizeNativeOutputLayoutForPresentationChange();
}

void WorldView::applyInputPaletteRuntimeSettings() const
{
	if (!m_runtime || !m_input)
		return;

	const QMap<QString, QString> &attrs   = m_runtime->worldAttributes();
	QPalette                      palette = m_input->palette();
	const QColor   inputBack    = parseColor(attrs.value(QStringLiteral("input_background_colour")));
	const QColor   inputText    = parseColor(attrs.value(QStringLiteral("input_text_colour")));
	constexpr QRgb fallbackBack = qRgb(0, 0, 0);
	constexpr QRgb fallbackText = qRgb(192, 192, 192);
	const QColor   resolvedBack = inputBack.isValid() ? inputBack : QColor::fromRgb(fallbackBack);
	QColor         resolvedText = inputText.isValid() ? inputText : QColor::fromRgb(fallbackText);
	if (resolvedText == resolvedBack)
		resolvedText = QColor::fromRgb(fallbackText);
	palette.setColor(QPalette::Base, resolvedBack);
	palette.setColor(QPalette::Text, resolvedText);
	palette.setColor(QPalette::Window, resolvedBack);
	m_input->setAutoFillBackground(true);
	m_input->setPalette(palette);
}

void WorldView::stopIncrementalHyperlinkRestyle()
{
	// Native output rendering no longer uses incremental hyperlink restyling.
}

int WorldView::tooltipStartDelayMs() const
{
	if (!m_runtime)
		return 400;
	const QString value  = m_runtime->worldAttributes().value(QStringLiteral("tool_tip_start_time"));
	bool          ok     = false;
	int           parsed = value.toInt(&ok);
	if (!ok || parsed <= 0)
		parsed = 400;
	return parsed;
}

int WorldView::tooltipVisibleDurationMs() const
{
	if (!m_runtime)
		return 5000;
	const QString value  = m_runtime->worldAttributes().value(QStringLiteral("tool_tip_visible_time"));
	bool          ok     = false;
	int           parsed = value.toInt(&ok);
	if (!ok || parsed <= 0)
		parsed = 5000;
	return parsed;
}

void WorldView::applyTooltipStartTimeRuntimeSetting()
{
	if (!m_tooltipTimer || !m_tooltipTimer->isActive() || m_pendingTooltipText.isEmpty())
		return;

	m_tooltipTimer->stop();
	const int delay = tooltipStartDelayMs();
	if (delay <= 0)
		showScheduledHotspotTooltip();
	else
		m_tooltipTimer->start(delay);
}

void WorldView::applyTooltipVisibleTimeRuntimeSetting()
{
	if (g_activeHotspotTooltipOwner != this || m_tooltipHotspot.isEmpty() || m_activeTooltipText.isEmpty() ||
	    !QToolTip::isVisible() || QToolTip::text() != m_activeTooltipText)
		return;

	QToolTip::hideText();
	QToolTip::showText(m_activeTooltipGlobalPos, m_activeTooltipText, this, QRect(),
	                   tooltipVisibleDurationMs());
}

void WorldView::scheduleHotspotTooltip(const QString &hotspotId, const QString &tooltipText,
                                       const QPoint &globalPos)
{
	scheduleHotspotTooltipOwned(hotspotId, tooltipText, globalPos, {}, 0);
}

void WorldView::scheduleMiniWindowHotspotTooltip(const MiniWindow &window, const QString &hotspotId,
                                                 const MiniWindowHotspot &hotspot, const QString &tooltipText,
                                                 const QPoint &globalPos)
{
	scheduleHotspotTooltipOwned(hotspotId, tooltipText, globalPos, window.name, hotspot.instanceId);
}

void WorldView::scheduleHotspotTooltipOwned(const QString &hotspotId, const QString &tooltipText,
                                            const QPoint &globalPos, const QString &windowName,
                                            const quint64 instanceId)
{
	if (tooltipText.isEmpty())
		return;

	if (m_tooltipTimer)
		m_tooltipTimer->stop();

	m_pendingTooltipHotspot           = hotspotId;
	m_pendingTooltipWindowName        = windowName;
	m_pendingTooltipHotspotInstanceId = instanceId;
	m_pendingTooltipText              = tooltipText;
	m_pendingTooltipGlobalPos         = globalPos;

	const int delay = tooltipStartDelayMs();
	if (delay <= 0)
	{
		showScheduledHotspotTooltip();
		return;
	}

	if (m_tooltipTimer)
		m_tooltipTimer->start(delay);
}

void WorldView::showScheduledHotspotTooltip()
{
	if (m_pendingTooltipText.isEmpty())
		return;

	const int duration = tooltipVisibleDurationMs();
	QToolTip::showText(m_pendingTooltipGlobalPos, m_pendingTooltipText, this, QRect(), duration);
	if (g_activeHotspotTooltipOwner && g_activeHotspotTooltipOwner != this)
	{
		g_activeHotspotTooltipOwner->m_tooltipHotspot.clear();
		g_activeHotspotTooltipOwner->m_activeTooltipWindowName.clear();
		g_activeHotspotTooltipOwner->m_activeTooltipHotspotInstanceId = 0;
		g_activeHotspotTooltipOwner->m_activeTooltipText.clear();
		g_activeHotspotTooltipOwner->m_activeTooltipGlobalPos = {};
	}
	g_activeHotspotTooltipOwner      = this;
	m_tooltipHotspot                 = m_pendingTooltipHotspot;
	m_activeTooltipWindowName        = m_pendingTooltipWindowName;
	m_activeTooltipHotspotInstanceId = m_pendingTooltipHotspotInstanceId;
	m_activeTooltipText              = m_pendingTooltipText;
	m_activeTooltipGlobalPos         = m_pendingTooltipGlobalPos;
	m_pendingTooltipHotspot.clear();
	m_pendingTooltipWindowName.clear();
	m_pendingTooltipHotspotInstanceId = 0;
	m_pendingTooltipText.clear();
	m_pendingTooltipGlobalPos = {};
}

void WorldView::clearPendingHotspotTooltip()
{
	if (m_tooltipTimer)
		m_tooltipTimer->stop();
	m_pendingTooltipHotspot.clear();
	m_pendingTooltipWindowName.clear();
	m_pendingTooltipHotspotInstanceId = 0;
	m_pendingTooltipText.clear();
	m_pendingTooltipGlobalPos = {};
}

void WorldView::hideActiveHotspotTooltip()
{
	if (g_activeHotspotTooltipOwner == this)
	{
		QToolTip::hideText();
		g_activeHotspotTooltipOwner = nullptr;
	}
	m_tooltipHotspot.clear();
	m_activeTooltipWindowName.clear();
	m_activeTooltipHotspotInstanceId = 0;
	m_activeTooltipText.clear();
	m_activeTooltipGlobalPos = {};
}

void WorldView::invalidateMiniWindowHotspotInteraction(const QString &windowName, const QString &hotspotId,
                                                       const quint64 instanceId)
{
	if (instanceId == 0)
		return;
	if (m_pendingTooltipWindowName == windowName && m_pendingTooltipHotspot == hotspotId &&
	    m_pendingTooltipHotspotInstanceId == instanceId)
		clearPendingHotspotTooltip();
	if (m_activeTooltipWindowName == windowName && m_tooltipHotspot == hotspotId &&
	    m_activeTooltipHotspotInstanceId == instanceId)
		hideActiveHotspotTooltip();
	if (m_hoverWindowName == windowName)
	{
		const MiniWindow *window = m_runtime ? m_runtime->miniWindow(windowName) : nullptr;
		if (!window || window->mouseOverHotspot.isEmpty() || window->mouseOverHotspot == hotspotId)
			clearHotspotCursor();
	}
}

void WorldView::refreshMiniWindowHotspotTooltip(const QString &windowName, const QString &hotspotId,
                                                const quint64 instanceId, const QString &tooltipText)
{
	const QString formattedTooltip = formatHotspotTooltip(tooltipText);
	if (m_pendingTooltipWindowName == windowName && m_pendingTooltipHotspot == hotspotId &&
	    m_pendingTooltipHotspotInstanceId == instanceId)
	{
		if (formattedTooltip.isEmpty())
			clearPendingHotspotTooltip();
		else
			m_pendingTooltipText = formattedTooltip;
	}
	if (m_activeTooltipWindowName != windowName || m_tooltipHotspot != hotspotId ||
	    m_activeTooltipHotspotInstanceId != instanceId)
		return;
	if (formattedTooltip.isEmpty())
	{
		hideActiveHotspotTooltip();
		return;
	}
	m_activeTooltipText = formattedTooltip;
	if (g_activeHotspotTooltipOwner == this && QToolTip::isVisible())
		QToolTip::showText(m_activeTooltipGlobalPos, m_activeTooltipText, this, QRect(),
		                   tooltipVisibleDurationMs());
}

double WorldView::lineOpacityForTimestamp(const QDateTime &when, const QDateTime &now) const
{
	if (!when.isValid())
		return 1.0;

	qint64 timeSinceArrived = when.secsTo(now);
	if (timeSinceArrived < 0)
		timeSinceArrived = 0;

	if (m_timeFadeCancelled.isValid())
	{
		const qint64 cancelled   = m_timeFadeCancelled.secsTo(now);
		const auto   resetWindow = static_cast<qint64>(m_fadeOutputBufferAfterSeconds) + m_fadeOutputSeconds;
		if (cancelled >= 0 && cancelled < resetWindow && when <= m_timeFadeCancelled)
		{
			timeSinceArrived = cancelled;
		}
	}

	if (timeSinceArrived <= m_fadeOutputBufferAfterSeconds)
		return 1.0;

	const double fadeLimit   = qBound(0.0, static_cast<double>(m_fadeOutputOpacityPercent) / 100.0, 1.0);
	const qint64 fadeElapsed = timeSinceArrived - m_fadeOutputBufferAfterSeconds;
	if (fadeElapsed >= m_fadeOutputSeconds)
		return fadeLimit;

	const double progress = static_cast<double>(fadeElapsed) / static_cast<double>(m_fadeOutputSeconds);
	const double opacity  = 1.0 - ((1.0 - fadeLimit) * progress);
	return qBound(fadeLimit, opacity, 1.0);
}

QTimer *WorldView::ensureFadeTimer() const
{
	if (m_fadeTimer)
		return m_fadeTimer;
	m_fadeTimer = new QTimer(const_cast<WorldView *>(this));
	m_fadeTimer->setSingleShot(true);
	connect(m_fadeTimer, &QTimer::timeout, this, [this] { requestNativeOutputRepaint(); });
	return m_fadeTimer;
}

void WorldView::updateFadeEnabledState()
{
	m_fadeEnabled =
	    m_fadeOutputBufferAfterSeconds > 0 && m_fadeOutputSeconds > 0 && m_fadeOutputOpacityPercent < 100;
	if (!m_fadeEnabled && m_fadeTimer)
		m_fadeTimer->stop();
	requestNativeOutputRepaint();
}

void WorldView::updateLineInformationTooltip(const QWidget *watched, const QMouseEvent *event,
                                             const WrapTextBrowser      *precomputedView,
                                             const QPoint               *precomputedPosInView,
                                             const NativeOutputPosition *precomputedHit,
                                             const bool *precomputedTextHit, const bool allowCacheBuild)
{
	auto hideLineInfoTooltip = [this]
	{
		clearPendingHotspotTooltip();
		if (m_tooltipHotspot == kLineInfoTooltipId)
			hideActiveHotspotTooltip();
	};

	if (!m_lineInformation || !m_runtime || !event)
	{
		hideLineInfoTooltip();
		return;
	}

	WrapTextBrowser     *view = nullptr;
	NativeOutputPosition hit;
	bool                 textHit = false;
	if (precomputedView && precomputedPosInView && precomputedHit)
	{
		view = const_cast<WrapTextBrowser *>(precomputedView);
		hit  = *precomputedHit;
		if (precomputedTextHit)
			textHit = *precomputedTextHit;
		else if (!nativeOutputHitTest(view, *precomputedPosInView, hit, nullptr, nullptr, allowCacheBuild,
		                              false, &textHit))
		{
			hideLineInfoTooltip();
			return;
		}
	}
	else
	{
		if (watched == m_output || watched == (m_output ? m_output->viewport() : nullptr))
			view = m_output;
		else if (watched == m_liveOutput || watched == (m_liveOutput ? m_liveOutput->viewport() : nullptr))
			view = m_liveOutput;
		if (!view)
			return;

		QPoint posInView;
		if (watched == view)
			posInView = view->viewport()->mapFrom(view, event->position().toPoint());
		else if (watched == view->viewport())
			posInView = event->position().toPoint();
		else
			posInView = view->viewport()->mapFromGlobal(event->globalPosition().toPoint());
		if (!nativeOutputHitTest(view, posInView, hit, nullptr, nullptr, allowCacheBuild, false, &textHit))
		{
			hideLineInfoTooltip();
			return;
		}
	}
	if (!textHit)
	{
		hideLineInfoTooltip();
		return;
	}

	const NativeOutputRenderLines &renderLines = nativeOutputRenderLines();
	if (hit.line < 0 || hit.line >= sizeToInt(renderLines.size()))
	{
		hideLineInfoTooltip();
		return;
	}

	const NativeOutputRenderLine &renderLine = renderLines.at(hit.line);
	const QString                 when =
	    renderLine.fadeTimestamp.isValid()
	        ? renderLine.fadeTimestamp.toLocalTime().toString(QStringLiteral("dddd, MMMM dd, HH:mm:ss"))
	        : QStringLiteral("(unknown time)");
	QString suffix;
	if (renderLine.flags & WorldRuntime::LineNote)
		suffix = QStringLiteral(", (note)");
	else if (renderLine.flags & WorldRuntime::LineInput)
		suffix = QStringLiteral(", (input)");
	const QString text = QStringLiteral("Line %1, %2%3").arg(hit.line + 1).arg(when).arg(suffix);
	scheduleHotspotTooltip(kLineInfoTooltipId, text, event->globalPosition().toPoint());
}

bool WorldView::event(QEvent *event)
{
	const bool devicePixelRatioChanged = event && event->type() == QEvent::DevicePixelRatioChange;
	const bool handled                 = QWidget::event(event);
	if (devicePixelRatioChanged)
	{
		m_nativeOutputPaintPlan.valid = false;
		m_nativeLayoutCacheValid      = false;
		m_nativeExactLayoutCache.clear();
		requestNativeOutputRepaint();
		syncMiniWindowDevicePixelRatio();
	}
	return handled;
}

void WorldView::resizeEvent(QResizeEvent *event)
{
	if (traceOutputBackfillEnabled())
	{
		const QScrollBar *const bar = m_output ? m_output->verticalScrollBar() : nullptr;
		qInfo().noquote() << QStringLiteral("[OutputBackfill] resize world=%1 size=%2x%3 value=%4 max=%5")
		                         .arg(traceWorldName(m_runtime))
		                         .arg(width())
		                         .arg(height())
		                         .arg(bar ? bar->value() : -1)
		                         .arg(bar ? bar->maximum() : -1);
	}
	QWidget::resizeEvent(event);
	if (isVisible() && outputClientWidth() > 0 && outputClientHeight() > 0)
		m_nawsOutputGeometryEstablished = true;
	emit callbackCommandUiPresentationChanged();
	updateWrapMargin();
	updateInputWrap();
	if (!m_defaultInputHeightApplied)
		applyDefaultInputHeight(true);
	refreshMiniWindows(true);
	if (m_commandInteractionEnabled && m_runtime)
	{
		// Preserve timing: plugins install only once the output area is actually sized/visible.
		m_runtime->installPendingPlugins();
		requestWorldOutputResizedNotification();
	}
	requestNativeRuntimeOutputPresentationSync(false, !m_frozen);
	requestSemanticOutputRepaint(SemanticOutputRepaint::PresentationVisible, true);
}

void WorldView::showEvent(QShowEvent *event)
{
	if (traceOutputBackfillEnabled())
	{
		const QScrollBar *const bar = m_output ? m_output->verticalScrollBar() : nullptr;
		qInfo().noquote() << QStringLiteral("[OutputBackfill] show world=%1 value=%2 max=%3")
		                         .arg(traceWorldName(m_runtime))
		                         .arg(bar ? bar->value() : -1)
		                         .arg(bar ? bar->maximum() : -1);
	}
	QWidget::showEvent(event);
	if (outputClientWidth() > 0 && outputClientHeight() > 0)
		m_nawsOutputGeometryEstablished = true;
	emit callbackCommandUiPresentationChanged();
	if (m_nativeOutputCanvas)
	{
		m_nativeOutputCanvas->setVisible(true);
		m_nativeOutputCanvas->raise();
	}
	syncOutputTextVisibilityForNativeCanvas();
	applyDefaultInputHeight(true);
	primeNativeOutputCaches();
	syncMiniWindowDevicePixelRatio();
	if (m_commandInteractionEnabled && m_runtime)
	{
		m_runtime->installPendingPlugins();
		m_lastQueuedOutputClientSizeValid = false;
		requestWorldOutputResizedNotification();
	}
	requestSemanticOutputRepaint(SemanticOutputRepaint::PresentationVisible, true);
}

void WorldView::mouseMoveEvent(QMouseEvent *event)
{
	if (m_mouseCaptured)
	{
		handleMiniWindowMouseMove(event, this);
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void WorldView::mouseReleaseEvent(QMouseEvent *event)
{
	if (m_mouseCaptured)
	{
		handleMiniWindowMouseRelease(event, this);
		event->accept();
		return;
	}
	QWidget::mouseReleaseEvent(event);
}

bool WorldView::eventFilter(QObject *watched, QEvent *event)
{
	if (m_outputSplitter && watched == m_outputSplitter->handle(1) &&
	    event->type() == QEvent::MouseButtonRelease)
	{
		QMetaObject::invokeMethod(this, [this] { persistScrollbackSplitRatio(); }, Qt::QueuedConnection);
	}
	const QWidget *outputViewport     = m_output ? m_output->viewport() : nullptr;
	const QWidget *liveOutputViewport = m_liveOutput ? m_liveOutput->viewport() : nullptr;
	const bool isOutputWidget = watched == m_outputContainer || watched == m_outputStack ||
	                            watched == m_outputSplitter || watched == m_outputScrollBar ||
	                            watched == m_output || watched == m_liveOutput || watched == outputViewport ||
	                            watched == liveOutputViewport;

	if (m_mouseCaptured &&
	    (event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonRelease))
	{
		if (auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
		    mouseEvent && handleCapturedMiniWindowMouseEvent(watched, mouseEvent))
		{
			event->accept();
			return true;
		}
	}

	if ((watched == m_outputContainer || watched == m_outputStack || watched == m_outputSplitter) &&
	    event->type() == QEvent::Resize)
	{
		if (isVisible() && outputClientWidth() > 0 && outputClientHeight() > 0)
			m_nawsOutputGeometryEstablished = true;
		emit callbackCommandUiPresentationChanged();
		if (watched == m_outputContainer || watched == m_outputStack)
			updateWrapMargin();
		refreshMiniWindows(true);
		requestWorldOutputResizedNotification();
	}

	if (isOutputWidget && event->type() == QEvent::ShortcutOverride)
	{
		if (const auto *keyEvent = dynamic_cast<QKeyEvent *>(event);
		    keyEvent && (hasWorldAcceleratorBinding(keyEvent) || claimsCtrlKeypadKey(keyEvent) ||
		                 hasCommandOptionShortcut(keyEvent) || hasCommandHistoryShortcut(keyEvent) ||
		                 hasOutputNavigationShortcut(keyEvent) || outputReviewAction(keyEvent)))
		{
			event->accept();
			return true;
		}
	}

	if (isOutputWidget && event->type() == QEvent::KeyPress)
	{
		if (auto *keyEvent = dynamic_cast<QKeyEvent *>(event))
		{
			if (keyEvent->matches(QKeySequence::Copy) && hasOutputSelection())
			{
				copySelection();
				event->accept();
				return true;
			}
			if (handleWorldHotkey(keyEvent))
			{
				event->accept();
				return true;
			}
			if (handleCommandOptionShortcut(keyEvent))
			{
				event->accept();
				return true;
			}
			if (handleCommandHistoryShortcut(keyEvent))
			{
				event->accept();
				return true;
			}
			if (handleOutputReviewShortcut(keyEvent))
				return true;

			if (handleOutputNavigationShortcut(keyEvent))
			{
				noteUserScrollAction();
				return true;
			}

			if (handleUnsentCtrlKeypadKey(keyEvent))
				return true;

			if (m_commandInteractionEnabled && m_globalViewSettings->allTypingToCommandWindow && m_input)
			{
				QKeyEvent forwarded(keyEvent->type(), keyEvent->key(), keyEvent->modifiers(),
				                    keyEvent->nativeScanCode(), keyEvent->nativeVirtualKey(),
				                    keyEvent->nativeModifiers(), keyEvent->text(), keyEvent->isAutoRepeat(),
				                    keyEvent->count());
				m_input->setFocus(Qt::OtherFocusReason);
				QCoreApplication::sendEvent(m_input, &forwarded);
				return true;
			}
		}
	}

	if (event->type() == QEvent::Wheel)
	{
		if (auto *wheel = dynamic_cast<QWheelEvent *>(event))
		{
			if (isOutputWidget && handleMiniWindowWheel(wheel, qobject_cast<QWidget *>(watched)))
			{
				event->accept();
				return true;
			}

			if (watched == m_outputContainer || watched == m_outputStack || watched == m_outputSplitter ||
			    watched == m_outputScrollBar || watched == m_output || watched == m_liveOutput ||
			    watched == outputViewport || watched == liveOutputViewport)
			{
				handleOutputWheel(wheel);
				event->accept();
				return true;
			}
		}
	}

	if (isOutputWidget)
	{
		auto                *watchedWidget         = qobject_cast<QWidget *>(watched);
		bool                 hasMouseMoveNativeHit = false;
		WrapTextBrowser     *mouseMoveHitView      = nullptr;
		QPoint               mouseMoveHitPosInView;
		NativeOutputPosition mouseMoveHit;
		bool                 mouseMoveTextHit = false;

		auto                 resolveMouseMoveNativeHit = [&]
		{
			if (event->type() != QEvent::MouseMove)
				return;
			auto *mouseEvent = dynamic_cast<QMouseEvent *>(event);
			if (!mouseEvent)
			{
				refreshHoveredHyperlinkFromCursor();
				return;
			}

			QString mouseMoveHref;
			if (nativeOutputHitTestForMouseEvent(watchedWidget, mouseEvent, mouseMoveHitView,
			                                     mouseMoveHitPosInView, mouseMoveHit, &mouseMoveHref, nullptr,
			                                     true, &mouseMoveTextHit))
			{
				hasMouseMoveNativeHit = true;
				applyHoveredHyperlink(mouseMoveHref);
				if (m_commandInteractionEnabled && m_runtime)
				{
					m_runtime->setWordUnderMenu(
					    mouseMoveTextHit ? wordAtNativeOutputPosition(mouseMoveHit) : QString(), true);
				}
			}
			else
			{
				refreshHoveredHyperlinkFromCursor();
				if (m_commandInteractionEnabled && m_runtime)
					m_runtime->setWordUnderMenu(QString(), false);
			}
		};

		bool handled = false;
		switch (event->type())
		{
		case QEvent::MouseMove:
			if (m_commandInteractionEnabled)
			{
				if (auto *mouseEvent = dynamic_cast<QMouseEvent *>(event))
					handled = handleMiniWindowMouseMove(mouseEvent, watchedWidget);
			}
			break;
		case QEvent::MouseButtonPress:
			if (m_commandInteractionEnabled)
			{
				if (auto *mouseEvent = dynamic_cast<QMouseEvent *>(event))
					handled = handleMiniWindowMousePress(mouseEvent, false, watchedWidget);
			}
			break;
		case QEvent::MouseButtonRelease:
			if (m_commandInteractionEnabled)
			{
				if (auto *mouseEvent = dynamic_cast<QMouseEvent *>(event))
					handled = handleMiniWindowMouseRelease(mouseEvent, watchedWidget);
			}
			break;
		case QEvent::MouseButtonDblClick:
			if (m_commandInteractionEnabled)
			{
				if (auto *mouseEvent = dynamic_cast<QMouseEvent *>(event))
					handled = handleMiniWindowMousePress(mouseEvent, true, watchedWidget);
			}
			break;
		case QEvent::Leave:
			if (m_commandInteractionEnabled)
				handleMiniWindowMouseLeave();
			applyHoveredHyperlink(QString());
			if (m_commandInteractionEnabled && m_runtime)
				m_runtime->setWordUnderMenu(QString(), false);
			if (m_tooltipHotspot == kLineInfoTooltipId)
				hideActiveHotspotTooltip();
			break;
		case QEvent::ContextMenu:
		{
			if (const auto *contextEvent = dynamic_cast<QContextMenuEvent *>(event))
			{
				const QPoint local = mapEventToOutputStack(QPointF(contextEvent->pos()), watchedWidget);
				if (m_outputStack && m_outputStack->rect().contains(local))
				{
					if (m_commandInteractionEnabled)
					{
						QString hotspotId;
						QString windowName;
						if (const auto *window = hitTestMiniWindow(local, hotspotId, windowName, true);
						    window && !hotspotId.isEmpty())
							handled = true;
					}
				}
			}
		}
		break;
		default:
			break;
		}

		if (!handled)
			resolveMouseMoveNativeHit();

		if (!handled &&
		    (event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonPress ||
		     event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick) &&
		    nativeOutputInteractionActive())
		{
			handled = handleNativeOutputMouseEvent(event, watchedWidget);
		}

		if (!handled && event->type() == QEvent::MouseMove)
		{
			if (auto *mouseEvent = dynamic_cast<QMouseEvent *>(event))
			{
				updateLineInformationTooltip(watchedWidget, mouseEvent,
				                             hasMouseMoveNativeHit ? mouseMoveHitView : nullptr,
				                             hasMouseMoveNativeHit ? &mouseMoveHitPosInView : nullptr,
				                             hasMouseMoveNativeHit ? &mouseMoveHit : nullptr,
				                             hasMouseMoveNativeHit ? &mouseMoveTextHit : nullptr, false);
			}
		}

		if (!handled && event->type() == QEvent::MouseButtonDblClick)
		{
			if (auto *dblClick = dynamic_cast<QMouseEvent *>(event);
			    dblClick && dblClick->button() == Qt::LeftButton &&
			    (m_doubleClickSends || m_doubleClickInserts))
			{
				QTimer::singleShot(0, this,
				                   [this]
				                   {
					                   QString selected = outputSelectedText().replace(
					                       QChar::ParagraphSeparator, QLatin1Char(' '));
					                   selected = selected.trimmed();
					                   if (selected.isEmpty())
						                   return;

					                   if (!m_commandInteractionEnabled)
						                   return;

					                   if (m_doubleClickSends)
					                   {
						                   if (!m_runtime || !m_runtime->isConnected())
							                   return;
						                   emit sendText(selected);
						                   return;
					                   }

					                   if (m_doubleClickInserts && m_input)
					                   {
						                   m_input->insertPlainText(selected);
						                   m_inputChanged = true;
					                   }
				                   });
			}
		}

		if (handled)
		{
			event->accept();
			return true;
		}
	}

	return QWidget::eventFilter(watched, event);
}

void WorldView::updateWrapMargin()
{
	if (!m_outputStack || !m_outputSplitter)
		return;
	if (m_outputStack->width() <= 0 || m_outputStack->height() <= 0)
		return;

	bool        layoutChanged = false;
	const QRect textRect = outputTextRectangleForClient(m_outputStack->size(),
	                                                    m_commandInteractionEnabled ? m_runtime : nullptr);
	const QRect effectiveRect =
	    textRect.isNull() ? QRect(0, 0, m_outputStack->width(), m_outputStack->height()) : textRect;
	if (m_outputSplitter->geometry() != effectiveRect)
	{
		m_outputSplitter->setGeometry(effectiveRect);
		layoutChanged = true;
	}
	static_cast<void>(synchronizeWrapMarginReservation(effectiveRect));

	auto applyMargin = [&layoutChanged](WrapTextBrowser *view)
	{
		if (!view)
			return;
		if (view->width() <= 0 || view->height() <= 0)
			return;

		const QMargins     currentMargins = view->viewportMarginsPublic();
		constexpr QMargins targetMargins(0, 0, 0, 0);
		if (currentMargins != targetMargins)
		{
			view->setViewportMarginsPublic(targetMargins.left(), targetMargins.top(), targetMargins.right(),
			                               targetMargins.bottom());
			layoutChanged = true;
		}
	};

	applyMargin(m_output);
	applyMargin(m_liveOutput);
	if (layoutChanged)
	{
		syncNativeOutputScrollBarsFromLayout(nativeOutputRenderLines());
		requestNativeOutputRepaint();
	}
}

void WorldView::synchronizeCallbackMiniWindowLayout()
{
	if (!m_outputStack || !m_outputSplitter || m_outputStack->width() <= 0 || m_outputStack->height() <= 0)
		return;
	const QRect textRect = outputTextRectangleForClient(m_outputStack->size(),
	                                                    m_commandInteractionEnabled ? m_runtime : nullptr);
	const QRect effectiveRect =
	    textRect.isNull() ? QRect(0, 0, m_outputStack->width(), m_outputStack->height()) : textRect;
	static_cast<void>(synchronizeWrapMarginReservation(effectiveRect));
}

bool WorldView::synchronizeWrapMarginReservation(const QRect &effectiveRect)
{
	const QSize clientSize        = m_outputStack ? m_outputStack->size() : QSize{};
	const QSize ownerSize         = size();
	const bool  ownsRuntimeLayout = m_commandInteractionEnabled && m_runtime && m_runtime->view() == this;
	quint64     layoutRevision    = 0;
	if (ownsRuntimeLayout)
	{
		m_runtime->synchronizeMiniWindowLayout(clientSize, ownerSize);
		layoutRevision = m_runtime->miniWindowLayoutPresentationRevision();
	}
	const bool textRectangleActive =
	    ownsRuntimeLayout && hasConfiguredTextRectangle(m_runtime->textRectangle());
	const WrapMarginReservationCacheKey cacheKey{effectiveRect,  clientSize,        ownerSize,
	                                             layoutRevision, ownsRuntimeLayout, textRectangleActive};
	if (const bool cacheHit = m_wrapMarginReservationCacheKey && *m_wrapMarginReservationCacheKey == cacheKey;
	    cacheHit)
		return false;

	const int previousReservedRight = m_wrapMarginReservationPixels;
	int       reservedRight         = 0;
	if (ownsRuntimeLayout && !textRectangleActive && !effectiveRect.isEmpty())
	{
		const auto windows = m_runtime->sortedMiniWindowsMutable();

		int        safeRight = effectiveRect.right() + 1;
		for (MiniWindow *window : windows)
		{
			if (!window || !window->show || window->temporarilyHide)
				continue;
			if ((window->flags & kMiniWindowDrawUnderneath) != 0)
				continue;

			QRect candidateRect;
			if (window->position == 6 || window->position == 7 || window->position == 8)
			{
				// For docked windows, use the laid-out rect when available so stacked
				// dock panes reserve their true left edge for NAWS calculations.
				if (!window->rect.isEmpty())
				{
					candidateRect = window->rect;
				}
				else
				{
					const int width = qMax(0, window->width);
					if (width <= 0)
						continue;
					candidateRect = QRect(effectiveRect.right() + 1 - width, effectiveRect.top(), width,
					                      effectiveRect.height());
				}
			}
			else
			{
				if (window->rect.isEmpty())
					continue;
				const bool absolute = (window->flags & kMiniWindowAbsoluteLocation) != 0;
				// Skip full-surface background modes; they are not overlay blockers.
				if (!absolute && window->position >= 0 && window->position <= 3)
					continue;
				if (!absolute && window->position == 13)
					continue;

				const bool rightHalf = window->rect.center().x() >= effectiveRect.center().x();
				if (!rightHalf)
					continue;
				candidateRect = window->rect;
			}

			const QRect overlap = candidateRect.intersected(effectiveRect);
			if (overlap.isEmpty())
				continue;
			safeRight = qMin(safeRight, overlap.left());
		}
		reservedRight = qMax(0, (effectiveRect.right() + 1) - safeRight);
	}
	m_wrapMarginReservationCacheKey = cacheKey;
	m_wrapMarginReservationPixels   = reservedRight;
	const bool reservationChanged   = m_wrapMarginReservationPixels != previousReservedRight;
	if (reservationChanged)
	{
		emit callbackCommandUiPresentationChanged();
		if (ownsRuntimeLayout)
			m_runtime->requestNawsWindowSizeRefresh();
	}
	return reservationChanged;
}

void WorldView::updateInputWrap() const
{
	if (!m_input)
		return;

	if (!m_wrapInput || m_wrapColumn <= 0)
	{
		// Mushclient parity: command input always wraps; wrap_input only constrains
		// the wrap point to wrap_column instead of full visible width.
		m_input->setLineWrapMode(QPlainTextEdit::WidgetWidth);
		m_input->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
		const QMargins     currentMargins = m_input->viewportMarginsPublic();
		constexpr QMargins targetMargins(0, 0, 0, 0);
		if (currentMargins != targetMargins)
			m_input->setViewportMarginsPublic(0, 0, 0, 0);
		return;
	}

	int iWidth = m_wrapColumn + 1;
	if (iWidth < 20)
		iWidth = 20;
	if (iWidth > MAX_LINE_WIDTH)
		iWidth = MAX_LINE_WIDTH;

	const int charWidth      = qMax(1, QFontMetrics(m_input->font()).horizontalAdvance(QLatin1Char('M')));
	const int desiredWidth   = iWidth * charWidth;
	const int frame          = m_input->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, m_input);
	const int availableWidth = qMax(1, m_input->width() - (frame * 2));
	int       leftMargin     = qMax(0, m_inputPixelOffset);
	int       rightMargin    = qMax(0, availableWidth - desiredWidth - leftMargin);

	// Never allow wrap margins to collapse the editable viewport.
	const int minVisibleWidth = charWidth * 2;
	const int maxMargins      = qMax(0, availableWidth - minVisibleWidth);
	if (leftMargin + rightMargin > maxMargins)
		rightMargin = qMax(0, maxMargins - leftMargin);
	if (leftMargin + rightMargin > maxMargins)
	{
		leftMargin  = 0;
		rightMargin = 0;
	}

	const QMargins currentMargins = m_input->viewportMarginsPublic();
	const QMargins targetMargins(leftMargin, 0, rightMargin, 0);
	if (currentMargins != targetMargins)
		m_input->setViewportMarginsPublic(leftMargin, 0, rightMargin, 0);
	m_input->setLineWrapMode(QPlainTextEdit::WidgetWidth);
	m_input->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
}

void WorldView::updateInputHeight() const
{
	if (!m_input)
		return;

	const int frame       = m_input->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, m_input);
	const int lineHeight  = QFontMetrics(m_input->font()).lineSpacing();
	const int inputChrome = inputVerticalChromePx(m_input, m_input->viewportMarginsPublic(), frame);
	const int singleLine  = lineHeight + inputChrome;
	if (!m_autoResizeCommandWindow)
	{
		m_input->setMinimumHeight(singleLine);
		m_input->setMaximumHeight(QWIDGETSIZE_MAX);
		ensureCursorVisibleNowAndQueued(m_input);
		m_autoResizeInputDocRevision     = -1;
		m_autoResizeInputBlockCount      = 0;
		m_autoResizeInputViewportWidth   = -1;
		m_autoResizeInputAppliedLines    = 1;
		m_autoResizeLastMinLines         = 1;
		m_autoResizeLastMaxLines         = 20;
		m_autoResizeLastWrapInput        = m_wrapInput;
		m_autoResizeLastWrapColumn       = m_wrapColumn;
		m_autoResizeLastInputPixelOffset = m_inputPixelOffset;
		return;
	}

	int minLines = qMax(1, m_autoResizeMinimumLines);
	int maxLines = qMax(1, m_autoResizeMaximumLines);
	if (minLines > maxLines)
		qSwap(minLines, maxLines);
	const bool policyUnchanged =
	    minLines == m_autoResizeLastMinLines && maxLines == m_autoResizeLastMaxLines &&
	    m_wrapInput == m_autoResizeLastWrapInput && m_wrapColumn == m_autoResizeLastWrapColumn &&
	    m_inputPixelOffset == m_autoResizeLastInputPixelOffset;

	qint64    lineCount     = 1;
	int       docRevision   = -1;
	int       docBlockCount = 1;
	const int viewportWidth = m_input->viewport() ? m_input->viewport()->width() : -1;
	if (QTextDocument *doc = m_input->document())
	{
		docRevision   = doc->revision();
		docBlockCount = qMax(1, doc->blockCount());
		lineCount     = docBlockCount;

		if (docBlockCount <= maxLines && m_input->lineWrapMode() == QPlainTextEdit::WidgetWidth)
		{
			if (QAbstractTextDocumentLayout *layout = doc->documentLayout())
				(void)layout->documentSize();

			// Above the maximum, additional rows cannot change height or scrolling.
			qint64 visualLines = 0;
			for (QTextBlock block = doc->begin(); block.isValid(); block = block.next())
			{
				const QTextLayout *layout           = block.layout();
				const int          blockVisualLines = layout ? qMax(1, layout->lineCount()) : 1;
				visualLines += blockVisualLines;
				if (visualLines > maxLines)
					break;
			}
			lineCount = qMax(qint64{1}, visualLines);

			const QTextCursor cursor              = m_input->textCursor();
			const int         documentEndPosition = qMax(0, doc->characterCount() - 1);
			if (cursor.position() >= documentEndPosition && lineCount > 1 && doc->blockCount() == 1)
			{
				const QString inputText = m_input->toPlainText();
				const bool    hasExplicitTrailingNewline =
				    inputText.endsWith(QLatin1Char('\n')) || inputText.endsWith(QLatin1Char('\r'));
				if (!hasExplicitTrailingNewline)
				{
					const QTextBlock   lastBlock  = doc->lastBlock();
					const QTextLayout *lastLayout = lastBlock.layout();
					if (lastLayout && lastLayout->lineCount() > 1)
					{
						const QTextLine lastLine = lastLayout->lineAt(lastLayout->lineCount() - 1);
						if (lastLine.isValid() && lastLine.textLength() == 0)
							--lineCount;
					}
				}
			}
		}

		// Never collapse explicit multiline input below block count even if
		// transient layout metrics under-report wrapped visual rows.
		lineCount = qMax(lineCount, qint64{docBlockCount});
	}

	auto targetHeightForLines = [lineHeight, inputChrome](const int lines)
	{ return (lineHeight * lines) + inputChrome; };

	auto applyHeightForLines = [this, &targetHeightForLines](const int lines)
	{
		const int targetHeight = targetHeightForLines(lines);
		if (m_input->minimumHeight() == targetHeight && m_input->maximumHeight() == targetHeight)
			return;
		m_input->setMinimumHeight(targetHeight);
		m_input->setMaximumHeight(targetHeight);
	};

	int targetLines = static_cast<int>(qBound(qint64{minLines}, lineCount, qint64{maxLines}));
	if (docRevision >= 0)
	{
		const bool docShapeUnchanged = docRevision == m_autoResizeInputDocRevision &&
		                               docBlockCount == m_autoResizeInputBlockCount &&
		                               viewportWidth == m_autoResizeInputViewportWidth;
		if (docShapeUnchanged && policyUnchanged && targetLines < m_autoResizeInputAppliedLines)
			targetLines = m_autoResizeInputAppliedLines;
	}
	applyHeightForLines(targetLines);
	if (m_splitter)
	{
		const int total = m_splitter->size().height();
		if (total > 0)
		{
			const int        targetHeight = qBound(0, targetHeightForLines(targetLines), total);
			const int        outputHeight = total - targetHeight;
			const QList<int> currentSizes = m_splitter->sizes();
			if (currentSizes.size() >= 2 &&
			    (qAbs(currentSizes.at(0) - outputHeight) > 1 || qAbs(currentSizes.at(1) - targetHeight) > 1))
			{
				m_splitter->setSizes(QList<int>() << outputHeight << targetHeight);
			}
		}
	}
	if (docRevision >= 0)
	{
		m_autoResizeInputDocRevision     = docRevision;
		m_autoResizeInputBlockCount      = docBlockCount;
		m_autoResizeInputViewportWidth   = viewportWidth;
		m_autoResizeInputAppliedLines    = targetLines;
		m_autoResizeLastMinLines         = minLines;
		m_autoResizeLastMaxLines         = maxLines;
		m_autoResizeLastWrapInput        = m_wrapInput;
		m_autoResizeLastWrapColumn       = m_wrapColumn;
		m_autoResizeLastInputPixelOffset = m_inputPixelOffset;
	}

	if (targetLines >= lineCount)
	{
		if (QScrollBar *const bar = m_input->verticalScrollBar())
			bar->setValue(bar->minimum());
		m_input->viewport()->update();
		return;
	}

	ensureCursorVisibleNowAndQueued(m_input);
}

void WorldView::applyDefaultInputHeight(bool setSplitterSizes)
{
	if (!m_input || m_defaultInputHeightApplied)
		return;

	const int frame       = m_input->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, m_input);
	const int lineHeight  = QFontMetrics(m_input->font()).lineSpacing();
	const int inputChrome = inputVerticalChromePx(m_input, m_input->viewportMarginsPublic(), frame);
	const int singleLine  = lineHeight + inputChrome;

	m_input->setMinimumHeight(singleLine);
	m_input->setMaximumHeight(singleLine);

	if (setSplitterSizes && m_splitter)
	{
		if (!isVisible())
		{
			m_input->setMaximumHeight(QWIDGETSIZE_MAX);
			return;
		}
		const int total = m_splitter->size().height();
		if (total > singleLine)
		{
			const int outputSize = total - singleLine;
			m_splitter->setSizes(QList<int>() << outputSize << singleLine);
			m_input->setMaximumHeight(QWIDGETSIZE_MAX);
			m_defaultInputHeightApplied = true;
			return;
		}
	}

	m_input->setMaximumHeight(QWIDGETSIZE_MAX);
}

void WorldView::addToHistory(const QString &text)
{
	if (m_noEcho && !m_alwaysRecordCommandHistory)
		return;
	if (m_historyLimit <= 0)
		return;

	const QString trimmed = text.trimmed();
	if (trimmed.isEmpty())
		return;
	if (text == m_lastCommand)
		return;

	appendDeduplicatedHistoryEntry(m_history, text, m_historyLimit);
	m_lastCommand = text;
}

void WorldView::addToHistoryForced(const QString &text)
{
	const bool savedNoEcho = m_noEcho;
	m_noEcho               = false;
	addToHistory(text);
	m_noEcho = savedNoEcho;
}

void WorldView::recallNextCommand()
{
	if (!m_commandInteractionEnabled)
		return;
	recallHistory(1);
}

void WorldView::recallPreviousCommand()
{
	if (!m_commandInteractionEnabled)
		return;
	recallHistory(-1);
}

void WorldView::repeatLastCommand()
{
	if (!m_commandInteractionEnabled || !m_input || m_lastCommand.isEmpty())
		return;
	emit sendText(m_lastCommand);
	resetHistoryRecall();
}

void WorldView::recallLastWord()
{
	if (!m_commandInteractionEnabled || !m_input)
		return;

	if (m_ctrlBackspaceDeletesLastWord)
	{
		QTextCursor cursor = m_input->textCursor();
		if (cursor.hasSelection())
		{
			cursor.removeSelectedText();
			m_input->setTextCursor(cursor);
			m_inputChanged = true;
			requestInputViewportSync();
			return;
		}

		const QString current = m_input->toPlainText();
		if (current.isEmpty())
			return;

		const int     position = cursor.position();
		QString       before   = current.left(position);
		const QString after    = current.mid(position);
		while (before.endsWith(QLatin1Char(' ')))
			before.chop(1);
		if (const qsizetype spacePos = before.lastIndexOf(QLatin1Char(' ')); spacePos < 0)
			before.clear();
		else
			before = before.left(spacePos);

		const QString updated = before + after;
		m_input->setPlainText(updated);
		cursor = m_input->textCursor();
		cursor.setPosition(sizeToInt(before.length()));
		m_input->setTextCursor(cursor);
		m_inputChanged = true;
		requestInputViewportSync();
		return;
	}

	if (m_history.isEmpty())
		return;

	QString line = m_history.last().trimmed();
	if (line.isEmpty())
		return;

	const qsizetype pos  = line.lastIndexOf(QLatin1Char(' '));
	const QString   word = line.mid(pos + 1);
	if (word.isEmpty())
		return;

	m_input->insertPlainText(word);
	m_inputChanged = true;
	requestInputViewportSync();
}

void WorldView::applyShortcutPreferences()
{
	QSet<QString>                             overrides;
	const QHash<QString, QList<QKeySequence>> shortcutsById =
	    QMudShortcutPreferenceUtils::effectiveShortcutMapForAppPreferences(&overrides);
	m_commandOptionNextShortcuts      = shortcutsById.value(QStringLiteral("CommandOptionNext"));
	m_commandOptionPreviousShortcuts  = shortcutsById.value(QStringLiteral("CommandOptionPrevious"));
	m_commandOptionBufferEndShortcuts = shortcutsById.value(QStringLiteral("CommandOptionBufferEnd"));
	m_nextCommandShortcuts            = shortcutsById.value(QStringLiteral("NextCommand"));
	m_previousCommandShortcuts        = shortcutsById.value(QStringLiteral("PreviousCommand"));
	m_displayStartShortcuts           = shortcutsById.value(QStringLiteral("DisplayStart"));
	m_displayPageUpShortcuts          = shortcutsById.value(QStringLiteral("DisplayPageUp"));
	m_displayPageDownShortcuts        = shortcutsById.value(QStringLiteral("DisplayPageDown"));
	m_displayEndShortcuts             = shortcutsById.value(QStringLiteral("DisplayEnd"));
	m_displayLineUpShortcuts          = shortcutsById.value(QStringLiteral("DisplayLineUp"));
	m_displayLineDownShortcuts        = shortcutsById.value(QStringLiteral("DisplayLineDown"));
	m_outputSplitStartShortcuts       = shortcutsById.value(QStringLiteral("OutputSplitStart"));
	m_outputSplitEndShortcuts         = shortcutsById.value(QStringLiteral("OutputSplitEnd"));
	m_recallLastWordShortcuts         = shortcutsById.value(QStringLiteral("RecallLastWord"));

	m_customShortcuts.clear();
	for (const QString &id : std::as_const(overrides))
	{
		const QList<QKeySequence> defaults = QMudShortcutPreferenceUtils::defaultShortcutsForId(id);
		for (const QKeySequence &shortcut : shortcutsById.value(id))
		{
			if (!defaults.contains(shortcut))
				m_customShortcuts.push_back(shortcut);
		}
	}

	const std::array reviewIds{
	    QStringLiteral("OutputReviewPreviousLine"), QStringLiteral("OutputReviewNextLine"),
	    QStringLiteral("OutputReviewPreviousWord"), QStringLiteral("OutputReviewNextWord"),
	    QStringLiteral("OutputReviewLineStart"),    QStringLiteral("OutputReviewLineEnd"),
	    QStringLiteral("OutputReviewLive"),
	};
	static_assert(reviewIds.size() == static_cast<std::size_t>(OutputReviewAction::Count));
	for (std::size_t i = 0; i < reviewIds.size(); ++i)
		m_outputReviewBindings[i] = {shortcutsById.value(reviewIds[i]), overrides.contains(reviewIds[i])};
}

std::optional<WorldView::OutputReviewAction> WorldView::outputReviewAction(const QKeyEvent *event) const
{
	if (!m_commandInteractionEnabled || !m_runtime)
		return std::nullopt;
	for (std::size_t i = 0; i < m_outputReviewBindings.size(); ++i)
	{
		const auto &[shortcuts, userConfigured] = m_outputReviewBindings[i];
		if (eventMatchesCachedShortcut(event, shortcuts) &&
		    (userConfigured || QAccessible::isActive() || m_runtime->hasMushReaderLiveSpeechOwner()))
			return static_cast<OutputReviewAction>(i);
	}
	return std::nullopt;
}

bool WorldView::handleOutputReviewShortcut(QKeyEvent *event) const
{
	const auto action = outputReviewAction(event);
	if (!action)
		return false;
	event->accept();
	moveOutputKeyboardReview(*action);
	return true;
}

void WorldView::removeLastHistoryEntry()
{
	if (m_history.isEmpty())
		return;
	m_history.removeLast();
	m_lastCommand = m_history.isEmpty() ? QString() : m_history.last();
	resetHistoryRecall();
}

QString WorldView::inputText() const
{
	if (!m_input)
		return {};
	return m_input->toPlainText();
}

bool WorldView::confirmReplaceTyping(const QString &replacement)
{
	return confirmReplaceTyping(replacement, CommandReplacementContext::General);
}

bool WorldView::confirmReplaceTyping(const QString &replacement, const CommandReplacementContext context)
{
	if (!m_inputChanged || !m_input)
		return true;

	const QString current = m_input->toPlainText();
	if (current.isEmpty())
		return true;

	if (m_confirmBeforeReplacingTyping)
	{
		constexpr int limit              = 200;
		QString       trimmedCurrent     = current;
		QString       trimmedReplacement = replacement;
		if (trimmedCurrent.size() > limit)
			trimmedCurrent = trimmedCurrent.left(limit) + QStringLiteral(" ...");
		if (trimmedReplacement.size() > limit)
			trimmedReplacement = trimmedReplacement.left(limit) + QStringLiteral(" ...");

		const int result =
		    QMessageBox::question(this, QStringLiteral("QMud"),
			                      QStringLiteral("Replace your typing of\n\n\"%1\"\n\nwith\n\n\"%2\"?")
			                          .arg(trimmedCurrent, trimmedReplacement),
			                      QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel);

		if (result != QMessageBox::Ok)
		{
			resetHistoryRecall();
			return false;
		}
	}

	const bool meetsPartialSaveThreshold = context != CommandReplacementContext::PartialHistoryRecall ||
	                                       current.size() >= m_partialSaveCharacterThreshold;
	if (m_saveDeletedCommand && meetsPartialSaveThreshold)
		addToHistory(current);

	return true;
}

bool WorldView::executeMacroByName(const QString &name)
{
	if (!m_commandInteractionEnabled || !m_runtime || name.isEmpty())
		return false;

	const QList<WorldRuntime::Macro> &macros = m_runtime->macros();
	const WorldRuntime::Macro        *macro  = nullptr;
	for (const auto &entry : macros)
	{
		const QString macroName = entry.attributes.value(QStringLiteral("name")).trimmed();
		if (macroName.compare(name, Qt::CaseInsensitive) == 0)
		{
			macro = &entry;
			break;
		}
	}
	if (!macro)
		return false;

	const QString send = macro->children.value(QStringLiteral("send"));
	if (send.isEmpty())
		return false;

	QString type = macro->attributes.value(QStringLiteral("type")).trimmed();
	if (type.isEmpty())
		type = QStringLiteral("replace");

	if (type == QStringLiteral("replace"))
	{
		if (!confirmReplaceTyping(send))
			return true;
		setInputText(send, false);
		return true;
	}
	if (type == QStringLiteral("send_now"))
	{
		const QMap<QString, QString> &attrs = m_runtime->worldAttributes();
		const QString noHistoryFlag = attrs.value(QStringLiteral("do_not_add_macros_to_command_history"));
		const bool    noHistory = (noHistoryFlag == QStringLiteral("1") ||
		                           noHistoryFlag.compare(QStringLiteral("y"), Qt::CaseInsensitive) == 0 ||
		                           noHistoryFlag.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0);
		m_runtime->setCurrentActionSource(WorldRuntime::eUserMacro);
		(void)m_runtime->executeUserMacroSendNow(send, !noHistory);
		m_runtime->setCurrentActionSource(WorldRuntime::eUnknownActionSource);
		return true;
	}
	if (type == QStringLiteral("insert"))
	{
		if (m_input)
		{
			m_input->insertPlainText(send);
			m_inputChanged = true;
			requestInputViewportSync();
		}
		return true;
	}

	return false;
}

namespace
{
	struct AcceleratorLookup
	{
			quint32 virt{0};
			quint16 keyCode{0};
			qint64  mapKey{0};
	};

#ifdef Q_OS_WIN
	[[nodiscard]] quint16 windowsNumpadVirtualKey(const quint32 nativeVirtualKey)
	{
		// Windows Alt+Numpad input can omit Qt::KeypadModifier.
		switch (nativeVirtualKey)
		{
		case 0x60: // VK_NUMPAD0
		case 0x61: // VK_NUMPAD1
		case 0x62: // VK_NUMPAD2
		case 0x63: // VK_NUMPAD3
		case 0x64: // VK_NUMPAD4
		case 0x65: // VK_NUMPAD5
		case 0x66: // VK_NUMPAD6
		case 0x67: // VK_NUMPAD7
		case 0x68: // VK_NUMPAD8
		case 0x69: // VK_NUMPAD9
		case 0x6A: // VK_MULTIPLY
		case 0x6B: // VK_ADD
		case 0x6D: // VK_SUBTRACT
		case 0x6F: // VK_DIVIDE
			return static_cast<quint16>(nativeVirtualKey);
		default:
			return 0;
		}
	}

	[[nodiscard]] bool windowsNumpadDigitVirtualKey(const quint32 nativeVirtualKey)
	{
		return nativeVirtualKey >= 0x60 && nativeVirtualKey <= 0x69; // VK_NUMPAD0..VK_NUMPAD9
	}
#endif

	[[nodiscard]] QChar keypadCharacterForKey(const int key)
	{
		if (key >= Qt::Key_0 && key <= Qt::Key_9)
			return QChar(u'0' + key - Qt::Key_0);
		switch (key)
		{
		case Qt::Key_Period:
		case Qt::Key_Comma:
			return u'.';
		case Qt::Key_Slash:
			return u'/';
		case Qt::Key_Asterisk:
			return u'*';
		case Qt::Key_Minus:
			return u'-';
		case Qt::Key_Plus:
			return u'+';
		default:
			return {};
		}
	}

	bool buildAcceleratorLookup(const QKeyEvent *event, const bool keypad, AcceleratorLookup &lookup)
	{
		if (!event)
			return false;

		const Qt::KeyboardModifiers mods = event->modifiers();
		if ((mods & Qt::MetaModifier) != 0)
			return false;

		const int key = event->key();
#ifdef Q_OS_WIN
		quint16 forcedWindowsNumpadKeyCode = 0;
		if (!keypad && (mods & Qt::AltModifier) != 0)
			forcedWindowsNumpadKeyCode = windowsNumpadVirtualKey(event->nativeVirtualKey());
#endif
		if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Meta ||
		    (key == Qt::Key_unknown
#ifdef Q_OS_WIN
		     && forcedWindowsNumpadKeyCode == 0
#endif
		     ))
			return false;

		lookup.virt = AcceleratorUtils::kVirtKeyFlag | AcceleratorUtils::kNoInvertFlag;
		if ((mods & Qt::ShiftModifier) != 0)
			lookup.virt |= AcceleratorUtils::kShiftFlag;
		if ((mods & Qt::ControlModifier) != 0)
			lookup.virt |= AcceleratorUtils::kControlFlag;
		if ((mods & Qt::AltModifier) != 0)
			lookup.virt |= AcceleratorUtils::kAltFlag;

#ifdef Q_OS_WIN
		lookup.keyCode = (forcedWindowsNumpadKeyCode != 0)
		                     ? forcedWindowsNumpadKeyCode
		                     : AcceleratorUtils::qtKeyToVirtualKey(static_cast<Qt::Key>(key), keypad);
#else
		lookup.keyCode = AcceleratorUtils::qtKeyToVirtualKey(static_cast<Qt::Key>(key), keypad);
#endif
		if (lookup.keyCode == 0)
			return false;

		lookup.mapKey = AcceleratorUtils::acceleratorMapKey(lookup.virt, lookup.keyCode);
		return true;
	}

	int findAcceleratorCommandForEvent(const WorldRuntime *runtime, const QKeyEvent *event,
	                                   const bool keypadHint, AcceleratorLookup *resolvedLookup = nullptr)
	{
		if (!runtime || !event)
			return -1;

		AcceleratorLookup lookup;
		if (!buildAcceleratorLookup(event, keypadHint, lookup))
			return -1;

		const int commandId = runtime->acceleratorCommandForKey(lookup.mapKey);
		if (commandId < 0)
			return -1;
		if (resolvedLookup)
			*resolvedLookup = lookup;
		return commandId;
	}
} // namespace

bool WorldView::hasWorldAcceleratorBinding(const QKeyEvent *event) const
{
	if (!m_commandInteractionEnabled || !m_runtime || !event)
		return false;

	const bool keypad = (event->modifiers() & Qt::KeypadModifier) != 0;
	return findAcceleratorCommandForEvent(m_runtime, event, keypad) >= 0;
}

bool WorldView::isWorldKeypadEnabled() const
{
	if (!m_runtime)
		return false;
	const QString enabled = m_runtime->worldAttributes().value(QStringLiteral("keypad_enable"));
	return enabled == QStringLiteral("1") || enabled.compare(QStringLiteral("y"), Qt::CaseInsensitive) == 0 ||
	       enabled.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
}

QChar WorldView::ctrlKeypadCharacter(const QKeyEvent *event)
{
	if (!event)
		return {};
	const Qt::KeyboardModifiers mods = event->modifiers();
	if ((mods & Qt::ControlModifier) == 0 ||
	    (mods & (Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier)) != 0)
		return {};
	if ((mods & Qt::KeypadModifier) != 0)
		return keypadCharacterForKey(event->key());
#ifdef Q_OS_WIN
	// Auto-repeats can arrive without Qt::KeypadModifier (see keypadRepeatFallback in
	// handleWorldHotkey); the native virtual key still identifies the numpad key.
	constexpr quint32 decimalVirtualKey = 0x6E; // VK_DECIMAL
	if (const quint32 virtualKey = event->nativeVirtualKey();
	    windowsNumpadVirtualKey(virtualKey) != 0 || virtualKey == decimalVirtualKey)
		return keypadCharacterForKey(event->key());
#endif
	return {};
}

bool WorldView::claimsCtrlKeypadKey(const QKeyEvent *event) const
{
	if (!m_commandInteractionEnabled || !m_runtime)
		return false;
	return !ctrlKeypadCharacter(event).isNull() && !eventMatchesCachedShortcut(event, m_customShortcuts);
}

bool WorldView::handleUnsentCtrlKeypadKey(QKeyEvent *event)
{
	if (!claimsCtrlKeypadKey(event))
		return false;
	// With the world keypad on, handleWorldHotkey has already sent the key; anything left over must
	// not be typed. With it off, the key types its character in the command input, as in MUSHclient.
	if (!isWorldKeypadEnabled() && m_input)
	{
		m_input->setFocus(Qt::OtherFocusReason);
		m_input->insertPlainText(ctrlKeypadCharacter(event));
		m_input->ensureCursorVisible();
		requestInputViewportSync();
	}
	event->accept();
	return true;
}

bool WorldView::hasCommandOptionShortcut(const QKeyEvent *event) const
{
	if (!m_commandInteractionEnabled || !event)
		return false;
	return (m_ctrlNGoesToNextCommand && eventMatchesCachedShortcut(event, m_commandOptionNextShortcuts)) ||
	       (m_ctrlPGoesToPreviousCommand &&
	        eventMatchesCachedShortcut(event, m_commandOptionPreviousShortcuts)) ||
	       (m_ctrlZGoesToEndOfBuffer && eventMatchesCachedShortcut(event, m_commandOptionBufferEndShortcuts));
}

bool WorldView::handleCommandOptionShortcut(QKeyEvent *event)
{
	if (!hasCommandOptionShortcut(event))
		return false;

	if (m_ctrlNGoesToNextCommand && eventMatchesCachedShortcut(event, m_commandOptionNextShortcuts))
	{
		recallNextCommand();
	}
	else if (m_ctrlPGoesToPreviousCommand &&
	         eventMatchesCachedShortcut(event, m_commandOptionPreviousShortcuts))
	{
		recallPreviousCommand();
	}
	else if (m_ctrlZGoesToEndOfBuffer && eventMatchesCachedShortcut(event, m_commandOptionBufferEndShortcuts))
	{
		if (m_scrollbackSplitActive)
			collapseScrollbackSplitToLiveOutput();
		else
			scrollOutputToEnd();
		clearNativeOutputSelection(true);
	}
	else
	{
		return false;
	}

	event->accept();
	return true;
}

bool WorldView::hasCommandHistoryShortcut(const QKeyEvent *event) const
{
	if (!m_commandInteractionEnabled || !event)
		return false;
	if (!m_altArrowRecallsPartial && !m_arrowRecallsPartial)
		return false;

	return eventMatchesCachedShortcut(event, m_nextCommandShortcuts) ||
	       eventMatchesCachedShortcut(event, m_previousCommandShortcuts);
}

bool WorldView::handleCommandHistoryShortcut(QKeyEvent *event)
{
	if (!hasCommandHistoryShortcut(event))
		return false;

	const int direction = eventMatchesCachedShortcut(event, m_previousCommandShortcuts) ? -1 : 1;
	recallPartialHistory(direction);

	event->accept();
	return true;
}

WorldView::OutputNavigationShortcut WorldView::outputNavigationShortcutForEvent(const QKeyEvent *event) const
{
	if (!event)
		return OutputNavigationShortcut::None;
	if (eventMatchesCachedShortcut(event, m_displayStartShortcuts) ||
	    eventMatchesCachedShortcut(event, m_outputSplitStartShortcuts))
		return OutputNavigationShortcut::Start;
	if (eventMatchesCachedShortcut(event, m_displayPageUpShortcuts))
		return OutputNavigationShortcut::PageUp;
	if (eventMatchesCachedShortcut(event, m_displayPageDownShortcuts))
		return OutputNavigationShortcut::PageDown;
	if (eventMatchesCachedShortcut(event, m_displayEndShortcuts) ||
	    eventMatchesCachedShortcut(event, m_outputSplitEndShortcuts))
		return OutputNavigationShortcut::End;
	if (eventMatchesCachedShortcut(event, m_displayLineUpShortcuts))
		return OutputNavigationShortcut::LineUp;
	if (eventMatchesCachedShortcut(event, m_displayLineDownShortcuts))
		return OutputNavigationShortcut::LineDown;
	return OutputNavigationShortcut::None;
}

bool WorldView::hasOutputNavigationShortcut(const QKeyEvent *event) const
{
	return outputNavigationShortcutForEvent(event) != OutputNavigationShortcut::None;
}

bool WorldView::handleOutputNavigationShortcut(QKeyEvent *event)
{
	switch (outputNavigationShortcutForEvent(event))
	{
	case OutputNavigationShortcut::Start:
		scrollOutputToStart();
		break;
	case OutputNavigationShortcut::PageUp:
		scrollOutputPageUp();
		break;
	case OutputNavigationShortcut::PageDown:
		scrollOutputPageDown();
		break;
	case OutputNavigationShortcut::End:
		scrollOutputToEnd();
		break;
	case OutputNavigationShortcut::LineUp:
		scrollOutputLineUp();
		break;
	case OutputNavigationShortcut::LineDown:
		scrollOutputLineDown();
		break;
	case OutputNavigationShortcut::None:
		return false;
	}

	if (event)
		event->accept();
	return true;
}

bool WorldView::eventMatchesCachedShortcut(const QKeyEvent *event, const QList<QKeySequence> &shortcuts)
{
	return QMudShortcutPreferenceUtils::eventMatchesAnyShortcut(event, shortcuts);
}

bool WorldView::handleWorldHotkey(QKeyEvent *event)
{
	if (!m_commandInteractionEnabled || !m_runtime || !event)
		return false;

	const Qt::KeyboardModifiers mods           = event->modifiers();
	const bool                  hasShift       = (mods & Qt::ShiftModifier) != 0;
	const bool                  hasCtrl        = (mods & Qt::ControlModifier) != 0;
	const bool                  hasAlt         = (mods & Qt::AltModifier) != 0;
	const bool                  hasMeta        = (mods & Qt::MetaModifier) != 0;
	const bool                  isRepeat       = event->isAutoRepeat();
	const bool                  keypadModifier = (mods & Qt::KeypadModifier) != 0;
	if (!isRepeat)
	{
		m_keypadRepeatArmed = false;
		m_keypadRepeatQtKey = 0;
		m_keypadRepeatCtrl  = false;
	}
	const bool keypadRepeatFallback = !keypadModifier && isRepeat && m_keypadRepeatArmed &&
	                                  event->key() == m_keypadRepeatQtKey && hasCtrl == m_keypadRepeatCtrl &&
	                                  !hasMeta && !hasAlt && !hasShift;
	const bool keypad               = keypadModifier || keypadRepeatFallback;

	auto       tryAccelerator = [&]() -> bool
	{
		AcceleratorLookup lookup;
		const int         commandId = findAcceleratorCommandForEvent(m_runtime, event, keypad, &lookup);
		if (commandId < 0)
			return false;

		m_runtime->setCurrentActionSource(WorldRuntime::eUserAccelerator);
		const bool ok = m_runtime->executeAcceleratorCommand(
		    commandId, AcceleratorUtils::acceleratorToString(lookup.virt, lookup.keyCode));
		m_runtime->setCurrentActionSource(WorldRuntime::eUnknownActionSource);
		return ok;
	};

	if (tryAccelerator())
	{
		event->accept();
		return true;
	}

	// 1) Macro hotkeys (F-keys and Alt+letter) as stored in macro names.
	if (!hasMeta)
	{
		QString   macroName;
		const int key = event->key();
		if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
		{
			if (!hasAlt)
			{
				macroName = QStringLiteral("F%1").arg(key - Qt::Key_F1 + 1);
				if (hasShift == hasCtrl)
				{
					if (hasShift)
						macroName.clear();
				}
				else if (hasShift)
					macroName += QStringLiteral("+Shift");
				else
					macroName += QStringLiteral("+Ctrl");
			}
		}
		else if (hasAlt && !hasCtrl && !hasShift && key >= Qt::Key_A && key <= Qt::Key_Z)
		{
			macroName = QStringLiteral("Alt+%1").arg(QChar(static_cast<char>('A' + (key - Qt::Key_A))));
		}

		if (!macroName.isEmpty())
		{
			if ((event->key() == Qt::Key_F1 || event->key() == Qt::Key_F6) && !hasShift && !hasCtrl)
			{
				AppController *app     = AppController::instance();
				const bool     f1Macro = app && app->getGlobalOption(QStringLiteral("F1macro")).toInt() != 0;
				if (!f1Macro)
					macroName.clear();
			}
			if (!macroName.isEmpty() && executeMacroByName(macroName))
			{
				event->accept();
				return true;
			}
		}
	}

	// 2) World keypad mapping from world properties.
	if (keypad)
	{
		if (isWorldKeypadEnabled())
		{
			const QChar token               = keypadCharacterForKey(event->key());
			const bool  userShortcutOwnsKey = hasCtrl && eventMatchesCachedShortcut(event, m_customShortcuts);
			if (!token.isNull() && !hasMeta && !hasAlt && !hasShift && !userShortcutOwnsKey)
			{
				const auto sendKeypadText = [&](const QString &text)
				{
					m_runtime->setCurrentActionSource(WorldRuntime::eUserKeypad);
					if (!isRepeat)
					{
						m_keypadRepeatArmed = true;
						m_keypadRepeatQtKey = event->key();
						m_keypadRepeatCtrl  = hasCtrl;
					}
					emit sendText(text);
					event->accept();
				};

				QString keyName = hasCtrl ? QStringLiteral("Ctrl+%1").arg(token) : QString(token);
				const QList<WorldRuntime::Keypad> &entries = m_runtime->keypadEntries();
				for (const WorldRuntime::Keypad &entry : entries)
				{
					if (entry.attributes.value(QStringLiteral("name"))
					        .compare(keyName, Qt::CaseInsensitive) == 0)
					{
						QString send = entry.content;
						send.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
						send.replace(QLatin1Char('\r'), QLatin1Char('\n'));
						const QStringList lines = send.split(QLatin1Char('\n'));
						QString           normalized;
						for (const QString &line : lines)
						{
							if (!line.trimmed().isEmpty())
							{
								normalized = line;
								break;
							}
						}
						send = normalized;
						if (!send.isEmpty())
						{
							sendKeypadText(send);
							return true;
						}
						break;
					}
				}

				// MUSHclient sends a blank line for a Ctrl+keypad key with no entry.
				if (claimsCtrlKeypadKey(event))
				{
					sendKeypadText(QString());
					return true;
				}
			}
		}
	}

	return false;
}

void WorldView::setInputText(const QString &text, bool markChanged)
{
	if (!m_input)
		return;
	m_settingText = true;
	m_input->setPlainText(text);
	QTextCursor cursor = m_input->textCursor();
	cursor.movePosition(QTextCursor::End);
	m_input->setTextCursor(cursor);
	m_settingText  = false;
	m_inputChanged = markChanged;
	requestInputViewportSync();
}

int WorldView::setCommandSelection(int first, int last) const
{
	if (!m_input)
		return eBadParameter;
	const QString current = m_input->toPlainText();
	const int     maxPos  = sizeToInt(current.size());
	const int     start   = qBound(0, first - 1, maxPos);
	const int     end     = qBound(0, last, maxPos);
	QTextCursor   cursor  = m_input->textCursor();
	cursor.setPosition(start);
	cursor.setPosition(end, QTextCursor::KeepAnchor);
	m_input->setTextCursor(cursor);
	ensureCursorVisibleNowAndQueued(m_input);
	return eOK;
}

int WorldView::setCommandWindowHeight(int height) const
{
	if (!m_input || !m_splitter)
		return eBadParameter;
	if (height < 0)
		return eBadParameter;
	const int total = m_splitter->size().height();
	if (total <= 0)
		return eBadParameter;
	const int outputSize = total - height;
	if (outputSize < 20)
		return eBadParameter;
	m_input->setMinimumHeight(0);
	m_input->setMaximumHeight(QWIDGETSIZE_MAX);
	m_splitter->setSizes(QList<int>() << outputSize << height);
	return eOK;
}

void WorldView::setWorldCursor(int cursorCode)
{
	const QCursor cursor = hotspotCursor(cursorCode);
	applyOutputCursor(&cursor);
}

void WorldView::recallPartialHistory(int direction)
{
	if (!m_input || m_history.isEmpty())
		return;

	if (m_inputChanged)
	{
		m_partialCommand = m_input->toPlainText();
		m_partialIndex   = sizeToInt(m_history.size());
	}

	if (m_partialCommand.isEmpty())
	{
		recallHistory(direction);
		return;
	}

	const auto findMatch = [&](const int step) -> int
	{
		int index = m_partialIndex;
		while (true)
		{
			index += step;
			if (index < 0 || index >= m_history.size())
				return -1;

			const QString candidate = m_history.at(index);
			if (!candidate.startsWith(m_partialCommand, Qt::CaseInsensitive))
				continue;
			if (candidate.compare(m_partialCommand, Qt::CaseInsensitive) == 0)
				continue;
			return index;
		}
	};

	const bool preferNewest = (direction < 0) || (m_partialIndex >= m_history.size());
	int        index        = preferNewest ? findMatch(-1) : findMatch(1);
	if (index < 0)
	{
		if (confirmReplaceTyping(QString(), CommandReplacementContext::PartialHistoryRecall))
			setInputText(QString());
		m_partialCommand.clear();
		m_partialIndex = -1;
		return;
	}

	const QString candidate = m_history.at(index);
	if (!confirmReplaceTyping(candidate, CommandReplacementContext::PartialHistoryRecall))
		return;

	const qsizetype candidateIndex = m_history.indexOf(candidate);
	m_partialIndex                 = candidateIndex < 0 ? -1 : sizeToInt(candidateIndex);
	setInputText(candidate);
}

void WorldView::recallHistory(int direction)
{
	if (!m_input || m_history.isEmpty())
		return;

	if (m_historyIndex == -1 && direction > 0)
	{
		if (m_arrowKeysWrap)
			m_historyIndex = 0;
		else
		{
			if (confirmReplaceTyping(QString()))
				setInputText(QString());
			return;
		}
	}

	const int lastIndex = sizeToInt(m_history.size()) - 1;
	if (direction < 0)
	{
		if (m_historyIndex < 0)
			m_historyIndex = lastIndex;
		else if (m_historyIndex > 0)
			m_historyIndex--;
		else
		{
			if (m_arrowKeysWrap)
				m_historyIndex = lastIndex;
			else
			{
				if (confirmReplaceTyping(QString()))
					setInputText(QString());
				m_historyIndex = -1;
				return;
			}
		}
	}
	else if (direction > 0)
	{
		if (m_historyIndex < 0)
			return;
		if (m_historyIndex >= lastIndex)
		{
			if (m_arrowKeysWrap)
				m_historyIndex = 0;
			else
			{
				if (confirmReplaceTyping(QString()))
					setInputText(QString());
				m_historyIndex = -1;
				return;
			}
		}
		else
			m_historyIndex++;
	}

	if (m_historyIndex >= 0 && m_historyIndex <= lastIndex)
	{
		const QString replacement = m_history.at(m_historyIndex);
		if (confirmReplaceTyping(replacement))
		{
			const qsizetype replacementIndex = m_history.indexOf(replacement);
			m_historyIndex                   = replacementIndex < 0 ? -1 : sizeToInt(replacementIndex);
			setInputText(replacement);
		}
	}
}

void WorldView::resetHistoryRecall()
{
	resetHistoryTraversal();
	m_inputChanged = false;
	resetTabCompletionCycle();
}

void WorldView::resetHistoryTraversal()
{
	m_historyIndex = -1;
	m_partialIndex = -1;
	m_partialCommand.clear();
}

void WorldView::resetTabCompletionCycle()
{
	m_tabCompletionCycleTargetLower.clear();
	m_tabCompletionCycleStartColumn = -1;
	m_tabCompletionCycleEndColumn   = -1;
	m_tabCompletionCycleLastSource  = -2;
	m_tabCompletionCycleActive      = false;
	m_tabCompletionCycleSeenCompletions.clear();
}

bool WorldView::tabCompleteOneLine(int startColumn, int endColumn, const QString &targetWordLower,
                                   const QString &line, bool insertSpace, QString *appliedCompletion,
                                   const QSet<QString> *skipCanonicalCompletions)
{
	if (!m_input || targetWordLower.isEmpty() || line.isEmpty())
		return false;

	int       i          = 0;
	const int lineLength = sizeToInt(line.size());
	while (i < lineLength)
	{
		while (i < lineLength && !line.at(i).isLetterOrNumber())
			++i;
		if (i >= lineLength)
			break;

		bool prefixMismatch = false;
		for (int j = 0; j < targetWordLower.size(); ++j)
		{
			const int index = i + j;
			if (index >= lineLength || line.at(index).toLower() != targetWordLower.at(j))
			{
				prefixMismatch = true;
				break;
			}
		}

		if (prefixMismatch)
		{
			while (i < lineLength && line.at(i).isLetterOrNumber())
				++i;
			continue;
		}

		int end = i;
		while (end < lineLength && !line.at(end).isSpace() &&
		       !m_globalViewSettings->wordDelimiters.contains(line.at(end)))
			++end;

		int completionEnd = end;
		if (m_tabCompletionExcludesSymbolSuffix)
		{
			while (completionEnd > i && isTabCompletionSymbol(line.at(completionEnd - 1)))
				--completionEnd;
		}

		const int replacementLength = completionEnd - i;
		if (replacementLength > targetWordLower.size())
		{
			QString replacement = line.mid(i, replacementLength);
			if (m_lowerCaseTabCompletion)
				replacement = replacement.toLower();
			const QString canonicalCompletion = replacement.toCaseFolded();
			if (skipCanonicalCompletions && skipCanonicalCompletions->contains(canonicalCompletion))
			{
				i = end;
				continue;
			}
			if (appliedCompletion)
				*appliedCompletion = replacement;
			if (m_runtime)
				m_runtime->firePluginTabComplete(replacement);
			if (insertSpace)
				replacement += QLatin1Char(' ');

			QTextCursor cursor = m_input->textCursor();
			cursor.setPosition(startColumn);
			cursor.setPosition(endColumn, QTextCursor::KeepAnchor);
			cursor.insertText(replacement);
			m_input->setTextCursor(cursor);
			m_inputChanged = true;
			return true;
		}

		i = end;
	}

	return false;
}

bool WorldView::handleTabCompletionKeyPress()
{
	if (!m_input)
		return false;

	QTextCursor cursor = m_input->textCursor();
	if (cursor.selectionStart() != cursor.selectionEnd())
	{
		resetTabCompletionCycle();
		return false;
	}

	const QString currentText = m_input->toPlainText();
	if (currentText.isEmpty())
	{
		resetTabCompletionCycle();
		return false;
	}

	int     endColumn = cursor.position();
	int     startColumn;
	int     lastSource = -2;
	QString targetWordLower;

	bool    continueCycle = m_tabCompletionCycleActive;
	if (continueCycle)
	{
		const bool cycleRangeValid = m_tabCompletionCycleStartColumn >= 0 &&
		                             m_tabCompletionCycleEndColumn > m_tabCompletionCycleStartColumn &&
		                             m_tabCompletionCycleEndColumn <= currentText.size();
		if (!cycleRangeValid || endColumn != m_tabCompletionCycleEndColumn)
			continueCycle = false;
	}

	if (continueCycle)
	{
		startColumn     = m_tabCompletionCycleStartColumn;
		endColumn       = m_tabCompletionCycleEndColumn;
		lastSource      = m_tabCompletionCycleLastSource;
		targetWordLower = m_tabCompletionCycleTargetLower;
		if (targetWordLower.isEmpty())
		{
			resetTabCompletionCycle();
			return false;
		}
	}
	else
	{
		m_tabCompletionCycleSeenCompletions.clear();
		if (endColumn <= 0 || endColumn > currentText.size())
		{
			resetTabCompletionCycle();
			return false;
		}

		startColumn = endColumn - 1;
		while (startColumn >= 0)
		{
			if (const QChar ch = currentText.at(startColumn);
			    ch.isSpace() || m_globalViewSettings->wordDelimiters.contains(ch))
				break;
			--startColumn;
		}
		++startColumn;
		if (m_tabCompletionExcludesSymbolPrefix)
		{
			while (startColumn < endColumn && isTabCompletionSymbol(currentText.at(startColumn)))
				++startColumn;
		}

		if (startColumn >= endColumn)
		{
			resetTabCompletionCycle();
			return false;
		}

		targetWordLower = currentText.mid(startColumn, endColumn - startColumn).toLower();
		if (targetWordLower.isEmpty())
		{
			resetTabCompletionCycle();
			return false;
		}
	}

	bool insertSpace = m_tabCompletionSpace;
	if (endColumn < currentText.size())
	{
		if (const QChar next = currentText.at(endColumn);
		    !next.isSpace() && !m_globalViewSettings->wordDelimiters.contains(next))
			insertSpace = true;
	}

	bool    completionApplied = false;
	int     matchedSource     = -2;
	QString matchedCompletion;

	if (!continueCycle &&
	    tabCompleteOneLine(startColumn, endColumn, targetWordLower, m_tabCompletionDefaults, insertSpace,
	                       &matchedCompletion, &m_tabCompletionCycleSeenCompletions))
	{
		completionApplied = true;
		matchedSource     = -1;
	}

	if (!completionApplied)
	{
		if (!m_runtime)
		{
			resetTabCompletionCycle();
			return false;
		}

		const auto &lines     = m_runtime->lines();
		int         startLine = sizeToInt(lines.size()) - 1;
		if (continueCycle)
		{
			if (lastSource >= 0)
				startLine = lastSource - 1;
			else if (lastSource == -1)
				startLine = sizeToInt(lines.size()) - 1;
		}

		int scanned = 0;
		for (int i = startLine; i >= 0; --i)
		{
			if (++scanned > m_tabCompletionLines)
				break;
			if (!tabCompleteOneLine(startColumn, endColumn, targetWordLower, lines.at(i).text, insertSpace,
			                        &matchedCompletion, &m_tabCompletionCycleSeenCompletions))
				continue;
			completionApplied = true;
			matchedSource     = i;
			break;
		}
	}

	if (!completionApplied)
	{
		resetTabCompletionCycle();
		return false;
	}

	cursor = m_input->textCursor();
	if (!matchedCompletion.isEmpty())
		m_tabCompletionCycleSeenCompletions.insert(matchedCompletion.toCaseFolded());
	m_tabCompletionCycleTargetLower = targetWordLower;
	m_tabCompletionCycleStartColumn = startColumn;
	m_tabCompletionCycleEndColumn   = cursor.position();
	m_tabCompletionCycleLastSource  = matchedSource;
	m_tabCompletionCycleActive      = true;
	return true;
}

void InputTextEdit::keyPressEvent(QKeyEvent *event)
{
	const bool plainTab = event->key() == Qt::Key_Tab && event->modifiers() == Qt::NoModifier;
	if (m_view && !plainTab)
		m_view->resetTabCompletionCycle();

#ifdef Q_OS_WIN
	const bool isKeypadDigit = (event->modifiers() & Qt::KeypadModifier) != 0 && event->key() >= Qt::Key_0 &&
	                           event->key() <= Qt::Key_9;
	const bool windowsAltNumpadDigitKey =
	    (event->modifiers() & Qt::AltModifier) != 0 &&
	    (isKeypadDigit || windowsNumpadDigitVirtualKey(event->nativeVirtualKey()));
	if (m_suppressNextAltNumpadCommit)
	{
		const Qt::KeyboardModifiers modifiers = event->modifiers();
		const bool                  plainPrintable =
		    (modifiers & (Qt::ControlModifier | Qt::MetaModifier)) == 0 && !event->text().isEmpty();
		if (plainPrintable)
		{
			m_suppressNextAltNumpadCommit = false;
			event->accept();
			return;
		}
		if (event->key() != Qt::Key_Shift && event->key() != Qt::Key_Control && event->key() != Qt::Key_Alt &&
		    event->key() != Qt::Key_Meta && event->key() != Qt::Key_AltGr)
		{
			m_suppressNextAltNumpadCommit = false;
		}
	}
#endif

	if (m_view && event->matches(QKeySequence::Copy) && m_view->hasOutputSelection())
	{
		m_view->copySelection();
		return;
	}

	if (m_view && m_view->handleWorldHotkey(event))
	{
#ifdef Q_OS_WIN
		if (windowsAltNumpadDigitKey)
			m_suppressNextAltNumpadCommit = true;
#endif
		return;
	}

	if (m_view && m_view->m_globalViewSettings->allTypingToCommandWindow)
	{
		if (m_view->handleOutputNavigationShortcut(event))
		{
			m_view->noteUserScrollAction();
			return;
		}
	}

	if (m_view && m_view->handleCommandOptionShortcut(event))
	{
#ifdef Q_OS_WIN
		if (windowsAltNumpadDigitKey)
			m_suppressNextAltNumpadCommit = true;
#endif
		return;
	}
	if (m_view && m_view->handleCommandHistoryShortcut(event))
	{
#ifdef Q_OS_WIN
		if (windowsAltNumpadDigitKey)
			m_suppressNextAltNumpadCommit = true;
#endif
		return;
	}

	if (m_view && m_view->handleOutputReviewShortcut(event))
		return;

	if (m_view && plainTab)
	{
		m_view->handleTabCompletionKeyPress();
		return;
	}

	const Qt::KeyboardModifiers modifiers  = event->modifiers();
	const bool enterWithoutActionModifiers = (modifiers == Qt::NoModifier || modifiers == Qt::KeypadModifier);

	if (m_view && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
	    enterWithoutActionModifiers)
	{
		QString text = toPlainText();
		if (m_view->m_runtime)
		{
			const QMap<QString, QString> &attrs     = m_view->m_runtime->worldAttributes();
			const auto                    isEnabled = [](const QString &value)
			{
				return value == QStringLiteral("1") ||
				       value.compare(QStringLiteral("y"), Qt::CaseInsensitive) == 0 ||
				       value.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
			};
			const bool    spellOnSend      = isEnabled(attrs.value(QStringLiteral("spell_check_on_send")));
			const bool    scriptingEnabled = m_view->m_runtime->luaScriptingAvailable();
			const QString scriptPrefix     = attrs.value(QStringLiteral("script_prefix"));
			const bool    scriptCommand =
			    scriptingEnabled && !scriptPrefix.isEmpty() && text.startsWith(scriptPrefix);
			if (spellOnSend && !scriptCommand)
			{
				if (AppController *app = AppController::instance())
					app->onCommandTriggered(QStringLiteral("SpellCheck"));
				text = toPlainText();
			}
		}
		emit m_view->sendText(text);
		if (m_view->m_autoRepeat)
		{
			m_view->setInputText(text);
			selectAll();
		}
		else
		{
			clear();
			m_view->m_inputChanged = false;
		}
		m_view->resetHistoryRecall();
		return;
	}

	if (event->matches(QKeySequence::Paste))
	{
		if (!m_view)
		{
			QPlainTextEdit::keyPressEvent(event);
			return;
		}
		const QString pasteText = QGuiApplication::clipboard()->text();
		m_view->pasteCommand(pasteText);
		return;
	}
	if (m_view && WorldView::eventMatchesCachedShortcut(event, m_view->m_recallLastWordShortcuts))
	{
		m_view->recallLastWord();
		return;
	}

	if (m_view && event->key() == Qt::Key_Escape)
	{
		if (m_view->isScrollbackSplitActive())
		{
			m_view->collapseScrollbackSplitToLiveOutput();
			return;
		}
		if (m_view->m_escapeDeletesInput)
		{
			if (m_view->m_saveDeletedCommand)
				m_view->addToHistory(toPlainText());
			clear();
			m_view->resetHistoryRecall();
			return;
		}
	}

	if (m_view && (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down))
	{
		const int direction = (event->key() == Qt::Key_Up) ? -1 : 1;
		bool      handled   = false;
		if (event->modifiers() == Qt::NoModifier)
		{
			if (m_view->m_arrowsChangeHistory)
			{
				QTextCursor cursor = textCursor();
				if (!cursor.atStart() && !cursor.atEnd())
				{
					QTextCursor probe(document());
					if (probe.movePosition(QTextCursor::Down))
					{
						cursor.clearSelection();
						if (!cursor.movePosition(direction < 0 ? QTextCursor::Up : QTextCursor::Down))
							cursor.movePosition(direction < 0 ? QTextCursor::Start : QTextCursor::End);
						setTextCursor(cursor);
						ensureCursorVisible();
						m_view->requestInputViewportSync();
						return;
					}
				}
				if (m_view->m_arrowRecallsPartial &&
				    (m_view->m_inputChanged || !m_view->m_partialCommand.isEmpty()))
					m_view->recallPartialHistory(direction);
				else
					m_view->recallHistory(direction);
				handled = true;
			}
		}
		if (handled)
		{
			return;
		}
	}

	if (m_view && m_view->handleUnsentCtrlKeypadKey(event))
		return;

	QPlainTextEdit::keyPressEvent(event);
	if (m_view)
		m_view->requestInputViewportSync();
}

void InputTextEdit::mousePressEvent(QMouseEvent *event)
{
	QPlainTextEdit::mousePressEvent(event);
	if (m_view)
		m_view->requestInputViewportSync();
}

void InputTextEdit::mouseReleaseEvent(QMouseEvent *event)
{
	QPlainTextEdit::mouseReleaseEvent(event);
	if (m_view)
		m_view->requestInputViewportSync();
}

bool InputTextEdit::event(QEvent *event)
{
#ifdef Q_OS_WIN
	if (m_suppressNextAltNumpadCommit && event->type() == QEvent::InputMethod)
	{
		if (const auto *ime = dynamic_cast<QInputMethodEvent *>(event); ime && !ime->commitString().isEmpty())
		{
			m_suppressNextAltNumpadCommit = false;
			event->accept();
			return true;
		}
	}
	if (event->type() == QEvent::FocusOut)
		m_suppressNextAltNumpadCommit = false;
#endif

	if (m_view && event->type() == QEvent::ShortcutOverride)
	{
		if (const auto *keyEvent = dynamic_cast<QKeyEvent *>(event))
		{
			const Qt::KeyboardModifiers modifiers = keyEvent->modifiers();
			const bool                  hasOnlyCtrl =
			    (modifiers & Qt::ControlModifier) != 0 &&
			    (modifiers & (Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier)) == 0;
			const bool isRecallLastWord =
			    WorldView::eventMatchesCachedShortcut(keyEvent, m_view->m_recallLastWordShortcuts);
			const bool isCopyShortcut =
			    keyEvent->matches(QKeySequence::Copy) || (hasOnlyCtrl && keyEvent->key() == Qt::Key_C);
			const bool isPasteShortcut = keyEvent->matches(QKeySequence::Paste);
			const bool isPlainTab      = modifiers == Qt::NoModifier && keyEvent->key() == Qt::Key_Tab;
			const bool isAllTypingOutputNavigationShortcut =
			    m_view->m_globalViewSettings->allTypingToCommandWindow &&
			    m_view->hasOutputNavigationShortcut(keyEvent);
			if (isRecallLastWord)
			{
				event->accept();
				return true;
			}
			if (isCopyShortcut && m_view->hasOutputSelection())
			{
				event->accept();
				return true;
			}
			// Qt retries an unmatched keypad key without Qt::KeypadModifier, so Ctrl+Numpad2 would
			// fire the Ctrl+2 "Select World 2" shortcut; claim it for the world keypad instead.
			if (isPasteShortcut || isPlainTab || isAllTypingOutputNavigationShortcut ||
			    m_view->hasWorldAcceleratorBinding(keyEvent) || m_view->claimsCtrlKeypadKey(keyEvent) ||
			    m_view->hasCommandOptionShortcut(keyEvent) || m_view->hasCommandHistoryShortcut(keyEvent) ||
			    m_view->outputReviewAction(keyEvent))
			{
				event->accept();
				return true;
			}
		}
	}

	return QPlainTextEdit::event(event);
}

void InputTextEdit::resizeEvent(QResizeEvent *event)
{
	QPlainTextEdit::resizeEvent(event);
	if (m_view)
		m_view->requestInputViewportSync();
}

void InputTextEdit::contextMenuEvent(QContextMenuEvent *event)
{
	QMenu *menu = createStandardContextMenu();
	if (m_view && menu)
	{
		for (const QList<QAction *> actions = menu->actions(); QAction *action : actions)
		{
			if (action && action->shortcut() == QKeySequence::Paste)
			{
				disconnect(action, nullptr, nullptr, nullptr);
				connect(action, &QAction::triggered, this,
				        [this]
				        {
					        const QString pasteText = QGuiApplication::clipboard()->text();
					        if (m_view)
					        {
						        m_view->pasteCommand(pasteText);
					        }
					        else
					        {
						        insertPlainText(pasteText);
						        ensureCursorVisibleNowAndQueued(this);
					        }
				        });
				break;
			}
		}
	}

	if (menu)
	{
		forceOpaqueMenu(menu);
		menu->exec(event->globalPos());
		delete menu;
		return;
	}

	QPlainTextEdit::contextMenuEvent(event);
}

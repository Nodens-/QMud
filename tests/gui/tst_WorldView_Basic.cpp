/*
 * QMud Project
 * Copyright (c) 2026 Panagiotis Kalogiratos (Nodens)
 *
 * File: tst_WorldView_Basic.cpp
 * Role: QTest coverage for WorldView Basic behavior.
 */

#include "AcceleratorUtils.h"
#include "AnsiSgrParseUtils.h"
#include "AppController.h"
#include "LuaCallbackEngine.h"
#include "MiniWindowUtils.h"
#include "NativePluginRegistry.h"
#include "PluginStatePersistenceTestAccess.h"
#include "TelnetProcessor.h"
#include "WorldChildWindow.h"
#include "WorldCommandProcessor.h"
#include "WorldOptions.h"
#include "WorldRuntimeTestAccess.h"
#include "WorldView.h"
#include "scripting/ScriptingErrors.h"

// ReSharper disable once CppUnusedIncludeDirective
#include <QAbstractButton>
// ReSharper disable once CppUnusedIncludeDirective
#include <QAbstractScrollArea>
#include <QAccessible>
// ReSharper disable once CppUnusedIncludeDirective
#include <QApplication>
#include <QBackingStore>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QPaintEvent>
// ReSharper disable once CppUnusedIncludeDirective
#include <QDialog>
// ReSharper disable once CppUnusedIncludeDirective
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
// ReSharper disable once CppUnusedIncludeDirective
#include <QInputMethodEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSemaphore>
#include <QShortcut>
// ReSharper disable once CppUnusedIncludeDirective
#include <QSplitter>
#include <QSplitterHandle>
#include <QStyleHints>
// ReSharper disable once CppUnusedIncludeDirective
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTimeZone>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
// ReSharper disable once CppUnusedIncludeDirective
#include <QWheelEvent>
// ReSharper disable once CppUnusedIncludeDirective
#include <QWindow>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <utility>

namespace
{
	using QTextBrowser = QAbstractScrollArea;
	WorldRuntime::TextRectangleSettings g_textRectangle;
	int                                 g_outputFontHeight{0};
	bool                                g_hasMushReaderLiveSpeechOwner{false};
	int                                 g_sendCommandCount{0};
	int                                 g_executeCommandCount{0};
	QString                             g_lastExecutedCommand;
	bool                                g_lastUserMacroHistory{false};
	unsigned short                      g_actionSourceDuringExecute{WorldRuntime::eUnknownActionSource};
	QString                             g_wordUnderMenu;
	bool                                g_wordUnderMenuResolved{false};

	struct AccessibleTextInsertRecord
	{
			QObject *object{nullptr};
			int      position{0};
			QString  text;
	};

	struct AccessibleTextUpdateRecord
	{
			QObject *object{nullptr};
			int      position{0};
			QString  removedText;
			QString  insertedText;
	};

	struct AccessibleAnnouncementRecord
	{
			QObject *object{nullptr};
			QString  message;
	};

	struct AccessibleTextCursorRecord
	{
			QObject *object{nullptr};
			int      position{0};
	};

	struct AccessibleTextSelectionRecord
	{
			QObject *object{nullptr};
			int      start{0};
			int      end{0};
	};

	QVector<AccessibleTextInsertRecord>    g_accessibleTextInsertRecords;
	QVector<AccessibleTextUpdateRecord>    g_accessibleTextUpdateRecords;
	QVector<AccessibleAnnouncementRecord>  g_accessibleAnnouncementRecords;
	QVector<AccessibleTextCursorRecord>    g_accessibleTextCursorRecords;
	QVector<AccessibleTextSelectionRecord> g_accessibleTextSelectionRecords;
	int                                    g_accessibleValueChangedCount{0};

	int                                    sizeToInt(const qsizetype value)
	{
		constexpr qsizetype kMin = 0;
		constexpr qsizetype kMax = std::numeric_limits<int>::max();
		return static_cast<int>(qBound(kMin, value, kMax));
	}

	/**
	 * @brief Installs a Lua plugin that records output-resize callback invocations.
	 * @param runtime Runtime that will own and dispatch the plugin.
	 * @param temporaryHome Temporary QMud home containing the plugin fixture.
	 * @param error Receives an error when installation cannot complete.
	 * @return `true` when the plugin was loaded successfully.
	 */
	bool installOutputResizeRecordingPlugin(WorldRuntime &runtime, const QTemporaryDir &temporaryHome,
	                                        QString &error)
	{
		const QString pluginsDirectory =
		    QDir(temporaryHome.path()).filePath(QStringLiteral("worlds/plugins"));
		if (!QDir().mkpath(pluginsDirectory))
		{
			error = QStringLiteral("Could not create plugin fixture directory");
			return false;
		}

		QFile pluginFile(QDir(pluginsDirectory).filePath(QStringLiteral("output_resize_recorder.xml")));
		if (!pluginFile.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
		{
			error = pluginFile.errorString();
			return false;
		}
		const QByteArray pluginXml = QByteArrayLiteral(R"xml(<?xml version="1.0" encoding="UTF-8"?>
<muclient>
  <plugin name="OutputResizeRecorder" author="QMud Test" id="bc8f3aaec867497b827af799" language="lua" enabled="y" save_state="n" sequence="100">
    <script><![CDATA[
function OnPluginWorldOutputResized()
  local count = tonumber(GetVariable("count") or "0") or 0
  SetVariable("count", tostring(count + 1))
  if WindowInfo("resize-layout", 1) ~= nil then
    SetVariable("presentation", string.format("%s|%d|%d|%d|%d",
      tostring(WindowInfo("resize-layout", 6)), WindowInfo("resize-layout", 10),
      WindowInfo("resize-layout", 11), WindowInfo("resize-layout", 12),
      WindowInfo("resize-layout", 13)))
  end
end
]]></script>
  </plugin>
</muclient>
)xml");
		if (pluginFile.write(pluginXml) != pluginXml.size())
		{
			error = pluginFile.errorString();
			return false;
		}
		pluginFile.close();

		runtime.setStartupDirectory(temporaryHome.path());
		runtime.setPluginsDirectory(QStringLiteral("worlds/plugins"));
		if (!runtime.loadPluginFile(QStringLiteral("output_resize_recorder.xml"), &error))
			return false;
		runtime.installPendingPlugins();
		return true;
	}

	/**
	 * @brief Returns the output-resize callbacks recorded by the test plugin.
	 * @param runtime Runtime that owns the recording plugin.
	 * @return Recorded callback count, or `-1` until the plugin has written its first value.
	 */
	int outputResizeCallbackCount(const WorldRuntime &runtime)
	{
		QString value;
		if (!runtime.findPluginVariable(QStringLiteral("bc8f3aaec867497b827af799"), QStringLiteral("count"),
		                                value))
			return -1;
		bool      ok    = false;
		const int count = value.toInt(&ok);
		return ok ? count : -1;
	}

	/**
	 * @brief Returns miniwindow presentation recorded by the output-resize callback.
	 * @param runtime Runtime that owns the recording plugin.
	 * @return Serialized presentation fields, or an empty string until recorded.
	 */
	QString outputResizePresentation(const WorldRuntime &runtime)
	{
		QString value;
		static_cast<void>(runtime.findPluginVariable(QStringLiteral("bc8f3aaec867497b827af799"),
		                                             QStringLiteral("presentation"), value));
		return value;
	}

	int stringIndexToInt(const qsizetype value)
	{
		constexpr qsizetype kMin = -1;
		constexpr qsizetype kMax = std::numeric_limits<int>::max();
		return static_cast<int>(qBound(kMin, value, kMax));
	}

	void captureAccessibleUpdate(QAccessibleEvent *event)
	{
		if (!event)
			return;
		if (event->type() == QAccessible::ValueChanged)
		{
			++g_accessibleValueChangedCount;
			return;
		}
		if (event->type() == QAccessible::TextCaretMoved)
		{
			const auto *cursorEvent = dynamic_cast<QAccessibleTextCursorEvent *>(event);
			if (!cursorEvent)
				return;
			g_accessibleTextCursorRecords.push_back({event->object(), cursorEvent->cursorPosition()});
			return;
		}
		if (event->type() == QAccessible::TextInserted)
		{
			const auto *insertEvent = dynamic_cast<QAccessibleTextInsertEvent *>(event);
			if (!insertEvent)
				return;
			g_accessibleTextInsertRecords.push_back(
			    {event->object(), insertEvent->changePosition(), insertEvent->textInserted()});
			return;
		}
		if (event->type() == QAccessible::TextUpdated)
		{
			const auto *updateEvent = dynamic_cast<QAccessibleTextUpdateEvent *>(event);
			if (!updateEvent)
				return;
			g_accessibleTextUpdateRecords.push_back({event->object(), updateEvent->changePosition(),
			                                         updateEvent->textRemoved(),
			                                         updateEvent->textInserted()});
			return;
		}
		if (event->type() == QAccessible::TextSelectionChanged)
		{
			const auto *selectionEvent = dynamic_cast<QAccessibleTextSelectionEvent *>(event);
			if (!selectionEvent)
				return;
			g_accessibleTextSelectionRecords.push_back(
			    {event->object(), selectionEvent->selectionStart(), selectionEvent->selectionEnd()});
			return;
		}
		if (event->type() == QAccessible::Announcement)
		{
			const auto *announcementEvent = dynamic_cast<QAccessibleAnnouncementEvent *>(event);
			if (!announcementEvent)
				return;
			g_accessibleAnnouncementRecords.push_back({event->object(), announcementEvent->message()});
		}
	}

	class ScopedAccessibleUpdateCapture
	{
		public:
			ScopedAccessibleUpdateCapture()
			    : m_previousActive(QAccessible::isActive()),
			      m_previousHandler(QAccessible::installUpdateHandler(captureAccessibleUpdate))
			{
				g_accessibleTextInsertRecords.clear();
				g_accessibleTextUpdateRecords.clear();
				g_accessibleAnnouncementRecords.clear();
				g_accessibleTextCursorRecords.clear();
				g_accessibleTextSelectionRecords.clear();
				g_accessibleValueChangedCount = 0;
				QAccessible::setActive(true);
			}

			~ScopedAccessibleUpdateCapture()
			{
				QAccessible::installUpdateHandler(m_previousHandler);
				QAccessible::setActive(m_previousActive);
				g_accessibleTextInsertRecords.clear();
				g_accessibleTextUpdateRecords.clear();
				g_accessibleAnnouncementRecords.clear();
				g_accessibleTextCursorRecords.clear();
				g_accessibleTextSelectionRecords.clear();
				g_accessibleValueChangedCount = 0;
			}

		private:
			bool                       m_previousActive{false};
			QAccessible::UpdateHandler m_previousHandler{nullptr};
	};

	class ScopedAccessibleActiveState
	{
		public:
			explicit ScopedAccessibleActiveState(const bool active)
			    : m_previousActive(QAccessible::isActive())
			{
				QAccessible::setActive(active);
			}

			~ScopedAccessibleActiveState()
			{
				QAccessible::setActive(m_previousActive);
			}

		private:
			bool m_previousActive{false};
	};

	std::map<quintptr, std::unique_ptr<WorldRuntime>>          g_testRuntimes;
	std::map<const WorldRuntime *, std::unique_ptr<WorldView>> g_testRuntimePrimaryViews;
	QVector<QPointer<WorldView>>                               g_testRuntimeViews;

	void releaseTestRuntimePrimary(const WorldRuntime *runtime)
	{
		const auto iterator = g_testRuntimePrimaryViews.find(runtime);
		if (iterator == g_testRuntimePrimaryViews.end())
			return;
		iterator->second->setRuntime(nullptr);
		g_testRuntimePrimaryViews.erase(iterator);
	}

	void ensureTestRuntimePrimary(WorldRuntime *runtime)
	{
		if (!runtime || runtime->view())
			return;
		std::unique_ptr<WorldView> &primaryView = g_testRuntimePrimaryViews[runtime];
		if (!primaryView)
			primaryView = std::make_unique<WorldView>();
		primaryView->setRuntime(runtime);
	}

	WorldRuntime *runtimeForTest(const quintptr identity = 1)
	{
		std::unique_ptr<WorldRuntime> &runtime = g_testRuntimes[identity];
		if (!runtime)
			runtime = std::make_unique<WorldRuntime>();
		return runtime.get();
	}

	void setTestWorldAttribute(const QString &key, const QString &value)
	{
		runtimeForTest()->setWorldAttribute(key, value);
	}

	void setTestQtAccessibilitySpeechEnabled(const bool enabled)
	{
		QMudNativePluginRegistry::setQtAccessibilitySpeechEnabled(runtimeForTest(), enabled);
	}

	void setTestTextRectangle(const WorldRuntime::TextRectangleSettings &settings)
	{
		runtimeForTest()->setTextRectangle(settings);
	}

	void trackTestRuntimeView(WorldView &view)
	{
		if (!g_testRuntimeViews.contains(&view))
			g_testRuntimeViews.push_back(&view);
	}

	void setTestRuntimeObserver(WorldView &view, WorldRuntime *runtime)
	{
		if (runtime)
		{
			Q_ASSERT(runtime->view() != &view);
			ensureTestRuntimePrimary(runtime);
		}
		view.setRuntimeObserver(runtime);
		view.setPassiveBufferView(false);
		if (runtime)
		{
			trackTestRuntimeView(view);
			QObject::connect(runtime, &WorldRuntime::miniWindowsChanged, &view,
			                 &WorldView::onMiniWindowsChanged, Qt::UniqueConnection);
		}
	}

	void setTestRuntime(WorldView &view, WorldRuntime *runtime)
	{
		releaseTestRuntimePrimary(runtime);
		view.setRuntime(runtime);
		if (runtime)
		{
			trackTestRuntimeView(view);
			QObject::connect(runtime, &WorldRuntime::miniWindowsChanged, &view,
			                 &WorldView::onMiniWindowsChanged, Qt::UniqueConnection);
		}
	}

	void setFakeMushReaderLiveSpeechOwner(const bool enable)
	{
		g_hasMushReaderLiveSpeechOwner = enable;
		QMudNativePluginRegistry::setMushReaderPluginEnabled(runtimeForTest(), enable);
	}

	const QMap<QString, QString> &emptyAttributes()
	{
		static const QMap<QString, QString> attrs;
		return attrs;
	}

	const QList<WorldRuntime::Keypad> &keypadStorage()
	{
		static const QList<WorldRuntime::Keypad> entries;
		return entries;
	}

	void resetTestState()
	{
		g_textRectangle                = {};
		g_outputFontHeight             = 0;
		g_hasMushReaderLiveSpeechOwner = false;
		g_sendCommandCount             = 0;
		g_executeCommandCount          = 0;
		g_lastExecutedCommand.clear();
		g_lastUserMacroHistory      = false;
		g_actionSourceDuringExecute = WorldRuntime::eUnknownActionSource;
		g_wordUnderMenu.clear();
		g_wordUnderMenuResolved = false;
		g_accessibleTextInsertRecords.clear();
		g_accessibleTextUpdateRecords.clear();
		g_accessibleAnnouncementRecords.clear();
		g_accessibleTextCursorRecords.clear();
		g_accessibleTextSelectionRecords.clear();
		g_accessibleValueChangedCount = 0;
		for (const QPointer<WorldView> &view : std::as_const(g_testRuntimeViews))
		{
			if (view)
				view->setRuntimeObserver(nullptr);
		}
		g_testRuntimeViews.clear();
		for (auto &[runtime, primaryView] : g_testRuntimePrimaryViews)
		{
			Q_UNUSED(runtime);
			primaryView->setRuntime(nullptr);
		}
		g_testRuntimePrimaryViews.clear();
		for (const auto &[identity, runtime] : std::as_const(g_testRuntimes))
		{
			Q_UNUSED(identity);
			if (runtime)
				runtime->setView(nullptr);
		}
		g_testRuntimes.clear();
		QMudNativePluginRegistry::setTestSpeechSink({});
	}

	class ScopedTestStateReset
	{
		public:
			ScopedTestStateReset() = default;

			~ScopedTestStateReset()
			{
				resetTestState();
			}
	};

	/**
	 * @brief Registers an output-target accelerator through the production runtime API.
	 * @param runtime Runtime that owns the accelerator.
	 * @param key Qt key that activates the accelerator.
	 * @param modifiers Required keyboard modifiers.
	 * @param keypad Require keypad-originated input when `true`.
	 * @param text Note text emitted when the accelerator executes.
	 * @return Allocated accelerator command id, or `-1` when the key cannot be registered.
	 */
	int registerOutputAccelerator(WorldRuntime &runtime, const Qt::Key key,
	                              const Qt::KeyboardModifiers modifiers, const bool keypad,
	                              const QString &text)
	{
		quint32 virt = AcceleratorUtils::kVirtKeyFlag | AcceleratorUtils::kNoInvertFlag;
		if ((modifiers & Qt::ShiftModifier) != 0)
			virt |= AcceleratorUtils::kShiftFlag;
		if ((modifiers & Qt::ControlModifier) != 0)
			virt |= AcceleratorUtils::kControlFlag;
		if ((modifiers & Qt::AltModifier) != 0)
			virt |= AcceleratorUtils::kAltFlag;
		const quint16 virtualKey = AcceleratorUtils::qtKeyToVirtualKey(key, keypad);
		if (virtualKey == 0)
			return -1;

		const int commandId = runtime.allocateAcceleratorCommand();
		if (commandId < 0)
			return -1;
		WorldRuntime::AcceleratorEntry entry;
		entry.text   = text;
		entry.sendTo = eSendToOutput;
		runtime.registerAccelerator(AcceleratorUtils::acceleratorMapKey(virt, virtualKey), commandId, entry);
		return commandId;
	}

	int boundedSizeToInt(const qsizetype value)
	{
		constexpr qsizetype kMin = 0;
		constexpr qsizetype kMax = std::numeric_limits<int>::max();
		return static_cast<int>(qBound(kMin, value, kMax));
	}

	QPushButton *findButtonByText(const QObject &root, const QString &text)
	{
		const auto buttons = root.findChildren<QPushButton *>();
		for (QPushButton *button : buttons)
		{
			if (button && button->text() == text)
				return button;
		}
		return nullptr;
	}

	QRadioButton *findRadioButtonByText(const QObject &root, const QString &text)
	{
		const auto buttons = root.findChildren<QRadioButton *>();
		for (QRadioButton *button : buttons)
		{
			if (button && button->text() == text)
				return button;
		}
		return nullptr;
	}

	QCheckBox *findCheckBoxByText(const QObject &root, const QString &text)
	{
		const auto boxes = root.findChildren<QCheckBox *>();
		for (QCheckBox *box : boxes)
		{
			if (box && box->text() == text)
				return box;
		}
		return nullptr;
	}

	void scheduleDialogInteraction(const std::function<bool(const QDialog *)> &matcher,
	                               const std::function<void(const QDialog *)> &action)
	{
		auto runner = std::make_shared<std::function<void(int)>>();
		*runner     = [runner, matcher, action](int retriesLeft)
		{
			for (QWidget *widget : QApplication::topLevelWidgets())
			{
				auto *dialog = qobject_cast<QDialog *>(widget);
				if (!dialog || !matcher(dialog))
					continue;
				action(dialog);
				return;
			}
			if (retriesLeft > 0)
				QTimer::singleShot(10, qApp, [runner, retriesLeft] { (*runner)(retriesLeft - 1); });
		};
		QTimer::singleShot(0, qApp, [runner] { (*runner)(300); });
	}

	QSplitter *findOutputSplitter(const WorldView &view)
	{
		const auto splitters = view.findChildren<QSplitter *>();
		for (QSplitter *splitter : splitters)
		{
			if (!splitter || splitter->count() != 2)
				continue;
			if (!qobject_cast<QTextBrowser *>(splitter->widget(0)) ||
			    !qobject_cast<QTextBrowser *>(splitter->widget(1)))
				continue;
			return splitter;
		}
		return nullptr;
	}

	QPair<QTextBrowser *, QTextBrowser *> findSplitOutputBrowsers(const WorldView &view)
	{
		QSplitter *splitter = findOutputSplitter(view);
		if (!splitter)
			return {nullptr, nullptr};
		auto *topBrowser    = qobject_cast<QTextBrowser *>(splitter->widget(0));
		auto *bottomBrowser = qobject_cast<QTextBrowser *>(splitter->widget(1));
		return {topBrowser, bottomBrowser};
	}

	QTextBrowser *findVisibleOutputBrowser(const WorldView &view)
	{
		const auto [topBrowser, bottomBrowser] = findSplitOutputBrowsers(view);
		QTextBrowser *bestBrowser              = nullptr;
		int           bestViewportArea         = -1;
		auto          viewportArea             = [](const QTextBrowser *browser)
		{
			if (!browser || !browser->viewport())
				return -1;
			if (!browser->isVisible() || !browser->viewport()->isVisible())
				return -1;
			if (browser->viewport()->visibleRegion().isEmpty())
				return -1;
			const int width  = browser->viewport()->width();
			const int height = browser->viewport()->height();
			if (width <= 1 || height <= 1)
				return -1;
			return width * height;
		};

		const std::array<QTextBrowser *, 2> browsers{topBrowser, bottomBrowser};
		for (QTextBrowser *browser : browsers)
		{
			const int area = viewportArea(browser);
			if (area <= 0)
				continue;
			if (area > bestViewportArea)
			{
				bestViewportArea = area;
				bestBrowser      = browser;
			}
		}
		if (!bestBrowser)
			bestBrowser = topBrowser ? topBrowser : bottomBrowser;
		return bestBrowser;
	}

	WorldRuntime::Macro makeMacro(const QString &name, const QString &type, const QString &send)
	{
		WorldRuntime::Macro macro;
		macro.attributes.insert(QStringLiteral("name"), name);
		macro.attributes.insert(QStringLiteral("type"), type);
		macro.children.insert(QStringLiteral("send"), send);
		return macro;
	}

	QWidget *findNativeOutputCanvas(const WorldView &view)
	{
		return view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
	}

	class PaintEventCounter final : public QObject
	{
		public:
			[[nodiscard]] int count() const
			{
				return m_count;
			}

			/** @brief Returns the union of actual widget paint regions.
			 * @return Damage delivered since the last reset.
			 */
			[[nodiscard]] const QRegion &region() const
			{
				return m_region;
			}
			/** @brief Clears observed paint events and damage. */
			void reset()
			{
				m_count  = 0;
				m_region = {};
			}
			/** @brief Records actual paint delivery.
			 * @param watched Event receiver.
			 * @param event Delivered event.
			 * @return Whether the base event filter consumed the event.
			 */
			bool eventFilter(QObject *watched, QEvent *event) override
			{
				if (watched && event && event->type() == QEvent::Paint)
				{
					if (const auto *paintEvent = dynamic_cast<const QPaintEvent *>(event))
					{
						++m_count;
						m_region += paintEvent->region();
					}
				}
				return QObject::eventFilter(watched, event);
			}

		private:
			int     m_count{0};
			QRegion m_region;
	};

	/** @brief Reads displayed RGB pixels without triggering another paint.
	 * @param canvas Native output widget whose backing pixels are observed.
	 * @return Normalized widget pixels, or an empty image if no raster backing store exists.
	 */
	QImage nativeOutputBackingImage(const QWidget *canvas)
	{
		QBackingStore *store   = canvas ? canvas->backingStore() : nullptr;
		const auto    *backing = store ? dynamic_cast<const QImage *>(store->paintDevice()) : nullptr;
		if (!backing)
			return {};
		const qreal  ratio    = backing->devicePixelRatio();
		const QPoint position = canvas->mapTo(canvas->window(), QPoint(0, 0));
		const QRect  area(qRound(position.x() * ratio), qRound(position.y() * ratio),
		                  qRound(canvas->width() * ratio), qRound(canvas->height() * ratio));
		QImage       image =
		    backing->copy(area).convertToFormat(QImage::Format_RGB888).convertToFormat(QImage::Format_RGB32);
		image.setDevicePixelRatio(ratio);
		return image;
	}

	QPoint findLineInformationPoint(const QTextBrowser          &browser,
	                                const std::function<bool()> &hasPendingLineInformation)
	{
		if (!browser.viewport())
			return {-1, -1};

		QWidget *root = browser.window();
		auto    *nativeCanvas =
		    root ? root->findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas")) : nullptr;
		QElapsedTimer readyTimer;
		readyTimer.start();
		constexpr qint64 kMaxReadyWaitMs       = 500;
		constexpr qint64 kMissingCanvasGraceMs = 50;
		while (readyTimer.elapsed() < kMaxReadyWaitMs)
		{
			if (!nativeCanvas && root)
				nativeCanvas = root->findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));

			const bool viewReady = root && root->isVisible() && browser.viewport()->isVisible() &&
			                       browser.viewport()->width() > 1 && browser.viewport()->height() > 1;
			if (viewReady && nativeCanvas && nativeCanvas->isVisible())
				break;
			if (viewReady && !nativeCanvas && readyTimer.elapsed() >= kMissingCanvasGraceMs)
				break;
			QCoreApplication::processEvents();
			QTest::qWait(1);
		}

		const QRect area = browser.viewport()->rect();
		const int   probeBottom =
		    qMin(area.bottom(), area.top() + qMax(24, QFontMetrics(browser.font()).height() * 6));
		const int probeRight = qMin(area.right(), area.left() + 320);

		auto      probePoint = [&browser, &hasPendingLineInformation](const QPoint &point)
		{
			QTest::mouseMove(browser.viewport(), point);
			QCoreApplication::processEvents();
			return hasPendingLineInformation();
		};

		const int lineHeight = qMax(1, QFontMetrics(browser.font()).height());
		const int candidateY = qMin(probeBottom, area.top() + (lineHeight / 2));
		for (int x = area.left() + 2; x <= probeRight; x += 12)
		{
			if (probePoint({x, candidateY}))
				return {x, candidateY};
		}

		for (int y = area.top(); y <= probeBottom; y += 4)
		{
			for (int x = area.left(); x <= probeRight; x += 4)
			{
				if (probePoint({x, y}))
					return {x, y};
			}
		}
		return {-1, -1};
	}

	void sendMiniWindowMouseMove(QWidget *viewport, const QWidget *outputStack, const QPoint &pointInStack)
	{
		const QPoint local  = viewport->mapFrom(outputStack, pointInStack);
		const QPoint global = viewport->mapToGlobal(local);
		QMouseEvent  moveEvent(QEvent::MouseMove, QPointF(local), QPointF(local), QPointF(global),
		                       Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(viewport, &moveEvent);
		QCoreApplication::processEvents();
	}

	void sendMiniWindowMouseRelease(QWidget *viewport, const QWidget *outputStack, const QPoint &pointInStack)
	{
		const QPoint local  = viewport->mapFrom(outputStack, pointInStack);
		const QPoint global = viewport->mapToGlobal(local);
		QMouseEvent  releaseEvent(QEvent::MouseButtonRelease, QPointF(local), QPointF(local), QPointF(global),
		                          Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QCoreApplication::sendEvent(viewport, &releaseEvent);
		QCoreApplication::processEvents();
	}

	/**
	 * Creates a visible production miniwindow fixture at rect.
	 *
	 * @param name Unique miniwindow identifier.
	 * @param rect Initial client-area geometry.
	 * @param flags Additional miniwindow flags.
	 * @param fill Backing-surface fill color.
	 * @param useAbsoluteLocation Whether rect is an absolute client-area position.
	 * @return The created production miniwindow.
	 */
	MiniWindow &appendTestMiniWindow(const QString &name, const QRect &rect, const int flags,
	                                 const QColor &fill, const bool useAbsoluteLocation = true)
	{
		WorldRuntime *const runtime     = runtimeForTest();
		const int           windowFlags = useAbsoluteLocation ? flags | kMiniWindowAbsoluteLocation : flags;
		if (runtime->windowCreate(name, rect.left(), rect.top(), rect.width(), rect.height(), 0, windowFlags,
		                          fill, {}) != eOK)
		{
			qFatal("Could not create production miniwindow test fixture");
		}
		MiniWindow *const window = WorldRuntimeTestAccess::miniWindow(*runtime, name);
		if (!window)
			qFatal("Production miniwindow fixture is missing after creation");
		runtime->windowShow(name, true);
		return *window;
	}

	struct MiniWindowCallbackInvocation
	{
			QString functionName;
			long    flags{0};
			QString hotspotId;
	};

	/**
	 * Installs world-Lua callbacks that persist each hotspot invocation for assertions.
	 *
	 * @param runtime Runtime that owns the world Lua engine.
	 */
	void installMiniWindowCallbackTrace(WorldRuntime &runtime)
	{
		runtime.setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
		runtime.setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
		WorldRuntimeTestAccess::initializeLuaScriptText(runtime, QStringLiteral(R"lua(
local callback_count = 0

local function record_callback(name, flags, hotspot_id)
	callback_count = callback_count + 1
	SetVariable("test_miniwindow_callback_count", tostring(callback_count))
	SetVariable("test_miniwindow_callback_" .. callback_count,
		string.format("%s|%d|%s", name, flags, hotspot_id))
end

for _, name in ipairs({
	"on_hotspot_down", "on_hotspot_up", "on_right_hotspot_down", "on_right_hotspot_up",
	"on_hotspot_over",
	"ordinary_capture_down", "ordinary_capture_up", "ordinary_capture_cancel",
	"drag_release_down", "drag_release_up", "drag_release_cancel", "drag_release_move",
	"drag_release_callback"
}) do
	_G[name] = function(flags, hotspot_id)
		record_callback(name, flags, hotspot_id)
	end
end
)lua"));
	}

	/**
	 * Reads the ordered callback trace emitted by installMiniWindowCallbackTrace.
	 *
	 * @param runtime Runtime that owns the callback trace variables.
	 * @return Invocations observed by the production Lua engine.
	 */
	QVector<MiniWindowCallbackInvocation> miniWindowCallbackTrace(const WorldRuntime &runtime)
	{
		QString countValue;
		if (!runtime.findVariable(QStringLiteral("test_miniwindow_callback_count"), countValue))
			return {};

		bool      countIsValid = false;
		const int count        = countValue.toInt(&countIsValid);
		if (!countIsValid || count < 0)
			return {};

		QVector<MiniWindowCallbackInvocation> result;
		result.reserve(count);
		for (int index = 1; index <= count; ++index)
		{
			QString value;
			if (!runtime.findVariable(QStringLiteral("test_miniwindow_callback_%1").arg(index), value))
				return {};
			const QStringList fields = value.split(QLatin1Char('|'), Qt::KeepEmptyParts);
			if (fields.size() != 3)
				return {};
			bool       flagsAreValid = false;
			const long flags         = fields.at(1).toLong(&flagsAreValid);
			if (!flagsAreValid)
				return {};
			result.push_back({fields.constFirst(), flags, fields.constLast()});
		}
		return result;
	}

	/**
	 * Installs the production Lua callbacks used by a resize-drag miniwindow fixture.
	 *
	 * @param runtime Runtime that owns the world Lua engine.
	 * @param windowName Test-controlled miniwindow identifier to resize.
	 * @param fill Backing-surface fill color retained while resizing.
	 */
	void installMiniWindowResizeCallbacks(WorldRuntime &runtime, const QString &windowName,
	                                      const QColor &fill)
	{
		runtime.setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
		runtime.setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
		WorldRuntimeTestAccess::initializeLuaScriptText(runtime, QStringLiteral(R"lua(
local window_name = "%1"
local fill_colour = %2
local callback_trace = ""

local function record_callback(name)
	callback_trace = callback_trace .. name .. ";"
	SetVariable("test_miniwindow_resize_trace", callback_trace)
end

function drag_test_resize_down(flags, hotspot_id)
	SetVariable("test_miniwindow_resize_press", string.format("%d:%d",
		WindowInfo(window_name, 17), WindowInfo(window_name, 18)))
	record_callback("down")
end

function drag_test_resize(flags, hotspot_id)
	local mouse_x = WindowInfo(window_name, 17)
	local mouse_y = WindowInfo(window_name, 18)
	local width = mouse_x - WindowInfo(window_name, 1) + 1
	local height = mouse_y - WindowInfo(window_name, 2) + 1
	local result = WindowResize(window_name, width, height, fill_colour)
	SetVariable("test_miniwindow_resize_move", string.format("%d:%d:%d:%d:%d",
		result, width, height, mouse_x, mouse_y))
	record_callback("move")
end

function drag_test_release_after_resize(flags, hotspot_id)
	SetVariable("test_miniwindow_resize_release", string.format("%d:%d:%d:%d",
		WindowInfo(window_name, 3), WindowInfo(window_name, 4),
		WindowInfo(window_name, 17), WindowInfo(window_name, 18)))
	record_callback("release")
end
)lua")
		                                                             .arg(windowName)
		                                                             .arg(MiniWindowUtils::colorToRef(fill)));
	}

	/**
	 * Installs the production Lua callback used by a move-drag miniwindow fixture.
	 *
	 * @param runtime Runtime that owns the world Lua engine.
	 * @param windowName Test-controlled miniwindow identifier to move.
	 * @param pressOffset Pointer position relative to the miniwindow at mouse press.
	 * @param flags Current miniwindow flags retained while moving.
	 */
	void installMiniWindowMoveCallback(WorldRuntime &runtime, const QString &windowName,
	                                   const QPoint &pressOffset, const int flags)
	{
		runtime.setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
		runtime.setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
		WorldRuntimeTestAccess::initializeLuaScriptText(runtime, QStringLiteral(R"lua(
local window_name = "%1"
local press_offset_x = %2
local press_offset_y = %3
local window_flags = %4

function drag_test_move(flags, hotspot_id)
	local mouse_x = WindowInfo(window_name, 17)
	local mouse_y = WindowInfo(window_name, 18)
	WindowPosition(window_name, mouse_x - press_offset_x, mouse_y - press_offset_y, 0, window_flags)
end
)lua")
		                                                             .arg(windowName)
		                                                             .arg(pressOffset.x())
		                                                             .arg(pressOffset.y())
		                                                             .arg(flags));
	}

	/**
	 * Installs a miniwindow hotspot through the production runtime API.
	 *
	 * @param runtime Runtime that owns the miniwindow.
	 * @param window Miniwindow that receives the hotspot.
	 * @param hotspotId Unique hotspot identifier.
	 * @param rect Hotspot content rectangle.
	 * @param mouseDown World-Lua mouse-down callback label.
	 * @param cancelMouseDown World-Lua canceled mouse-down callback label.
	 * @param mouseUp World-Lua mouse-up callback label.
	 * @param moveCallback World-Lua drag callback label.
	 * @param releaseCallback World-Lua drag-release callback label.
	 * @return Production API result.
	 */
	int installTestMiniWindowHotspot(WorldRuntime &runtime, const MiniWindow &window,
	                                 const QString &hotspotId, const QRect &rect,
	                                 const QString &mouseDown = {}, const QString &cancelMouseDown = {},
	                                 const QString &mouseUp = {}, const QString &moveCallback = {},
	                                 const QString &releaseCallback = {})
	{
		const int addResult = runtime.windowAddHotspot(window.name, hotspotId, rect.left(), rect.top(),
		                                               rect.right() + 1, rect.bottom() + 1, {}, {}, mouseDown,
		                                               cancelMouseDown, mouseUp, {}, 0, 0, {});
		if (addResult != eOK || (moveCallback.isEmpty() && releaseCallback.isEmpty()))
			return addResult;
		return runtime.windowDragHandler(window.name, hotspotId, moveCallback, releaseCallback, 0, {});
	}

	QVector<WorldRuntime::LineEntry> makeBenchmarkLines(const QString &prefix, const int count,
	                                                    const bool includeAgedTimestamps = false)
	{
		QVector<WorldRuntime::LineEntry> lines;
		lines.reserve(qMax(0, count));
		const QDateTime now = QDateTime::currentDateTime();
		for (int i = 0; i < count; ++i)
		{
			WorldRuntime::LineEntry entry;
			entry.text       = QStringLiteral("%1-%2").arg(prefix).arg(i, 5, 10, QLatin1Char('0'));
			entry.flags      = WorldRuntime::LineOutput;
			entry.hardReturn = true;
			entry.lineNumber = i + 1;
			if (includeAgedTimestamps)
				entry.time = now.addSecs(-7200 + i);
			lines.push_back(entry);
		}
		return lines;
	}

	WorldRuntime::LineEntry makeRuntimeLine(const QString &text, const int flags, const bool hardReturn,
	                                        const qint64 lineNumber)
	{
		WorldRuntime::LineEntry entry;
		entry.text       = text;
		entry.flags      = flags;
		entry.hardReturn = hardReturn;
		entry.lineNumber = lineNumber;
		return entry;
	}

	WorldRuntime::StyleSpan makeFullSpan(const QString &text, const QColor &fore, const QColor &back)
	{
		WorldRuntime::StyleSpan span;
		span.length  = boundedSizeToInt(text.size());
		span.fore    = fore;
		span.back    = back;
		span.changed = true;
		return span;
	}

	QVector<WorldRuntime::StyleSpan> spansFromStyledChunks(const QVector<QMudStyledChunk> &chunks,
	                                                       QString                        &plainText)
	{
		QVector<WorldRuntime::StyleSpan> spans;
		plainText.clear();
		for (const QMudStyledChunk &chunk : chunks)
		{
			if (chunk.text.isEmpty())
				continue;
			plainText += chunk.text;

			WorldRuntime::StyleSpan span;
			span.length     = boundedSizeToInt(chunk.text.size());
			span.bold       = chunk.state.bold;
			span.underline  = chunk.state.underline;
			span.italic     = chunk.state.italic;
			span.blink      = chunk.state.blink;
			span.strike     = chunk.state.strike;
			span.actionType = chunk.state.actionType;
			span.action     = chunk.state.action;
			span.hint       = chunk.state.hint;
			span.variable   = chunk.state.variable;
			span.startTag   = chunk.state.startTag;
			const QColor fore(chunk.state.fore);
			const QColor back(chunk.state.back);
			if (fore.isValid())
			{
				span.fore    = fore;
				span.changed = true;
			}
			if (back.isValid())
			{
				span.back    = back;
				span.changed = true;
			}
			if (span.changed || span.bold || span.underline || span.italic || span.blink || span.strike ||
			    span.actionType != WorldRuntime::ActionNone)
				spans.push_back(span);
		}
		return spans;
	}

	bool colorsMatchExactly(const QColor &lhs, const QColor &rhs)
	{
		return lhs.red() == rhs.red() && lhs.green() == rhs.green() && lhs.blue() == rhs.blue() &&
		       lhs.alpha() == rhs.alpha();
	}

	bool colorsMatchWithinTolerance(const QColor &lhs, const QColor &rhs, const int tolerance)
	{
		return qAbs(lhs.red() - rhs.red()) <= tolerance && qAbs(lhs.green() - rhs.green()) <= tolerance &&
		       qAbs(lhs.blue() - rhs.blue()) <= tolerance && qAbs(lhs.alpha() - rhs.alpha()) <= tolerance;
	}

	int countPixelsNearColor(const QImage &image, const QColor &target, const int tolerance = 8)
	{
		int count = 0;
		for (int y = 0; y < image.height(); ++y)
		{
			for (int x = 0; x < image.width(); ++x)
			{
				if (colorsMatchWithinTolerance(image.pixelColor(x, y), target, tolerance))
					++count;
			}
		}
		return count;
	}

	int countWidgetPixelsNearColor(QWidget *widget, const QRect &rect, const QColor &target,
	                               const int tolerance = 8)
	{
		if (!widget)
			return 0;
		const QRect bounded = rect.intersected(widget->rect());
		if (bounded.isEmpty())
			return 0;
		const QImage image = widget->grab(bounded).toImage().convertToFormat(QImage::Format_ARGB32);
		if (image.isNull())
			return 0;
		return countPixelsNearColor(image, target, tolerance);
	}

	bool widgetRectMostlyMatchesColor(QWidget *widget, const QRect &rect, const QColor &target,
	                                  const int percent = 80)
	{
		if (!widget)
			return false;
		const QRect bounded = rect.intersected(widget->rect());
		if (bounded.isEmpty())
			return false;
		const QImage image = widget->grab(bounded).toImage().convertToFormat(QImage::Format_ARGB32);
		if (image.isNull())
			return false;
		const int totalPixels = image.width() * image.height();
		if (totalPixels <= 0)
			return false;
		return countPixelsNearColor(image, target) * 100 >= totalPixels * percent;
	}

	void appendRuntimeOutputText(WorldView &view, const QString &text,
	                             const QVector<WorldRuntime::StyleSpan> &spans, const bool note,
	                             const bool newLine)
	{
		if (WorldRuntime *const runtime = view.runtime(); runtime)
		{
			if (spans.isEmpty())
				runtime->outputText(text, note, newLine);
			else
				runtime->outputStyledText(text, spans, note, newLine);
			return;
		}

		if (note)
		{
			if (spans.isEmpty())
				view.appendNoteText(text, newLine);
			else
				view.appendNoteTextStyled(text, spans, newLine);
		}
		else
		{
			if (spans.isEmpty())
				view.appendOutputText(text, newLine);
			else
				view.appendOutputTextStyled(text, spans, newLine);
		}
	}

	class RuntimeOutputWriter
	{
		public:
			explicit RuntimeOutputWriter(WorldView &view) : m_view(view)
			{
			}

			void appendOutputText(const QString &text, const bool newLine = true) const
			{
				appendRuntimeOutputText(m_view, text, {}, false, newLine);
			}

			void appendOutputTextStyled(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
			                            const bool newLine = true) const
			{
				appendRuntimeOutputText(m_view, text, spans, false, newLine);
			}

			void appendNoteText(const QString &text, const bool newLine = true) const
			{
				appendRuntimeOutputText(m_view, text, {}, true, newLine);
			}

			void appendNoteTextStyled(const QString &text, const QVector<WorldRuntime::StyleSpan> &spans,
			                          const bool newLine = true) const
			{
				appendRuntimeOutputText(m_view, text, spans, true, newLine);
			}

		private:
			WorldView &m_view;
	};

	RuntimeOutputWriter runtimeOutputForTest(WorldView &view)
	{
		return RuntimeOutputWriter(view);
	}

} // namespace

/**
 * @brief QTest fixture covering WorldView Basic scenarios.
 */
class tst_WorldView_Basic : public QObject
{
		Q_OBJECT

	private:
		/**
		 * @brief Prepares visible synthetic output with room for scrolling in either direction.
		 * @param view Output view under test.
		 * @param observer Whether to use a passive observer instead of an interactive world view.
		 * @return True when the test window has become exposed.
		 */
		[[nodiscard]] static bool prepareSelectionScrollView(WorldView &view, const bool observer = false)
		{
			view.resize(760, 460);
			if (observer)
			{
				setTestRuntimeObserver(view, runtimeForTest());
				view.setPassiveBufferView(true);
			}
			else
				setTestRuntime(view, runtimeForTest());
			view.show();
			if (!QTest::qWaitForWindowExposed(&view))
				return false;
			for (int i = 0; i < 300; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("selection-scroll-%1 abcdefghijklmnopqrstuvwxyz").arg(i), true);
			QCoreApplication::processEvents();
			view.scrollOutputToStart();
			view.scrollOutputLines(100);
			QCoreApplication::processEvents();
			return true;
		}

		/**
		 * @brief Moves a held selection pointer without waiting for a timer interval.
		 * @param pane Pane receiving the drag event.
		 * @param globalPos Pointer position in screen coordinates.
		 */
		static void moveSelectionScrollPointer(const QTextBrowser &pane, const QPoint &globalPos)
		{
			QWidget *const viewport = pane.viewport();
			const QPoint   local    = viewport->mapFromGlobal(globalPos);
			QCursor::setPos(globalPos);
			QMouseEvent move(QEvent::MouseMove, QPointF(local), QPointF(globalPos), Qt::NoButton,
			                 Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(viewport, &move);
		}

		/**
		 * @brief Prepares focused command input with deterministic history and wrapping options.
		 * @param view View receiving the input events.
		 * @param partialRecall Whether plain arrows recall matching prefixes.
		 * @return True when the window is exposed and input has focus.
		 */
		[[nodiscard]] static bool prepareHistoryArrowView(WorldView &view, const bool partialRecall)
		{
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("arrow_recalls_partial"),
			                      partialRecall ? QStringLiteral("1") : QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("arrow_keys_wrap"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));
			setTestWorldAttribute(QStringLiteral("save_deleted_command"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("confirm_before_replacing_typing"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));
			view.resize(520, 480);
			setTestRuntime(view, runtimeForTest());
			view.show();
			if (!QTest::qWaitForWindowExposed(&view) || view.setCommandWindowHeight(160) != eOK)
				return false;
			view.inputEditor()->setFocus();
			QCoreApplication::processEvents();
			return view.inputEditor()->hasFocus();
		}

		/**
		 * @brief Produces synthetic single-line, newline-separated or visually wrapped command text.
		 * @param form Requested command layout.
		 * @return Synthetic command text.
		 */
		[[nodiscard]] static QString historyArrowText(const QString &form)
		{
			if (form == QStringLiteral("newline"))
				return QStringLiteral("entry first\nentry middle\nentry last");
			if (form == QStringLiteral("wrapped"))
				return QStringLiteral("entry ") + QStringLiteral("segment ").repeated(42);
			return QStringLiteral("entry ");
		}

		static QPoint findHyperlinkPoint(WorldView &view, QTextBrowser &browser, const QString &href)
		{
			if (!browser.viewport() || href.isEmpty())
				return {-1, -1};

			auto         *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QElapsedTimer timer;
			timer.start();
			while (timer.elapsed() < 500)
			{
				const bool ready = nativeCanvas && nativeCanvas->isVisible() && view.isVisible() &&
				                   browser.viewport()->isVisible() && browser.viewport()->width() > 1 &&
				                   browser.viewport()->height() > 1;
				if (ready)
					break;
				QCoreApplication::processEvents();
				QTest::qWait(1);
			}
			if (!nativeCanvas || !nativeCanvas->isVisible() || !view.isVisible() ||
			    !browser.viewport()->isVisible() || browser.viewport()->width() <= 1 ||
			    browser.viewport()->height() <= 1)
			{
				return {-1, -1};
			}

			auto matchesHref = [&href](const QString &candidate)
			{ return candidate == href || QUrl::fromPercentEncoding(candidate.toUtf8()) == href; };
			auto probePoint = [&view, &browser, &matchesHref](const QPoint &point)
			{
				WrapTextBrowser                *matchedView = nullptr;
				WorldView::NativeOutputPosition position;
				QString                         candidate;
				const QPoint                    globalPoint = browser.viewport()->mapToGlobal(point);
				return view.nativeOutputHitTestGlobal(globalPoint, matchedView, position, &candidate, nullptr,
				                                      true, true) &&
				       matchesHref(candidate);
			};

			const QRect area = browser.viewport()->rect();
			const int   fastBottom =
			    qMin(area.bottom(), area.top() + qMax(24, QFontMetrics(browser.font()).height() * 4));
			const int fastRight = qMin(area.right(), area.left() + 320);
			for (int y = area.top() + 1; y <= fastBottom; y += 2)
			{
				for (int x = area.left() + 1; x <= fastRight; x += 2)
				{
					if (probePoint({x, y}))
						return {x, y};
				}
			}

			for (int y = area.top() + 1; y <= fastBottom; y += 6)
			{
				for (int x = area.left() + 1; x <= fastRight; x += 6)
				{
					if (probePoint({x, y}))
						return {x, y};
				}
			}

			for (int y = area.top() + 1; y <= area.bottom(); y += 12)
			{
				for (int x = area.left() + 1; x <= area.right(); x += 12)
				{
					if (probePoint({x, y}))
						return {x, y};
				}
			}
			return {-1, -1};
		}

		static QPoint findNonHyperlinkPoint(const WorldView &view, const QTextBrowser &browser)
		{
			if (!browser.viewport())
				return {-1, -1};

			const QRect area = browser.viewport()->rect();
			for (int y = area.top() + 1; y <= area.bottom(); y += 4)
			{
				for (int x = area.left() + 1; x <= area.right(); x += 4)
				{
					WrapTextBrowser                *matchedView = nullptr;
					WorldView::NativeOutputPosition position;
					QString                         candidate;
					const QPoint globalPoint = browser.viewport()->mapToGlobal(QPoint(x, y));
					if (view.nativeOutputHitTestGlobal(globalPoint, matchedView, position, &candidate,
					                                   nullptr, true, false) &&
					    candidate.isEmpty())
					{
						return {x, y};
					}
				}
			}
			return {-1, -1};
		}

		static void makeNativeLayoutCacheExact(const WorldView                          &view,
		                                       const WorldView::NativeOutputRenderLines &lines,
		                                       const int wrapWidthPixels, const int localWrapWidthPixels,
		                                       const int lineSpacingSetting, const QFont &layoutFont)
		{
			static_cast<void>(view.ensureNativeLayoutRange(lines, 0, sizeToInt(lines.size()) - 1,
			                                               wrapWidthPixels, localWrapWidthPixels,
			                                               lineSpacingSetting, layoutFont));
		}

		// NOLINTBEGIN(readability-convert-member-functions-to-static)
	private slots:
		/** @brief Verifies sparse render projections retain unchanged rows and isolate every edited range. */
		void sparseRenderProjectionKeepsBorrowedHistoryImmutable()
		{
			WorldOutputRenderModel::RenderLines original;
			for (int i = 0; i < 2048; ++i)
			{
				WorldOutputRenderModel::RenderLine row;
				row.text = QString::number(i);
				original.push_back(std::move(row));
			}
			auto projected = original.project();
			QCOMPARE(&std::as_const(projected).at(1000), &std::as_const(original).at(1000));
			projected[10].text = QStringLiteral("changed");
			projected.remove(20, 40);
			WorldOutputRenderModel::RenderLine added;
			added.text = QStringLiteral("appended");
			projected.push_back(std::move(added));
			QCOMPARE(projected.size(), qsizetype{2009});
			QCOMPARE(projected.at(10).text, QStringLiteral("changed"));
			QCOMPARE(std::as_const(original).at(10).text, QStringLiteral("10"));
			QCOMPARE(&std::as_const(projected).at(960), &std::as_const(original).at(1000));
			QCOMPARE(std::as_const(projected).last().text, QStringLiteral("appended"));
			auto copied     = projected;
			copied[10].text = QStringLiteral("separate");
			QCOMPARE(std::as_const(projected).at(10).text, QStringLiteral("changed"));
			copied.remove(0, copied.size());
			QCOMPARE(original.size(), qsizetype{2048});
			QCOMPARE(projected.size(), qsizetype{2009});
		}

		/** @brief Retains suffix ownership and runtime positions through edits and subsequent head removal. */
		void sparseProjectionSplicesSuffixWithoutCopyingRetainedRows()
		{
			using Lines = WorldOutputRenderModel::RenderLines;
			using Row   = WorldOutputRenderModel::RenderLine;
			Lines original;
			for (int i = 0; i < 2048; ++i)
			{
				Row row;
				row.text                  = QString::number(i);
				row.firstRuntimeLineIndex = 1000 + i;
				original.push_back(std::move(row));
			}
			auto projected = original.project();
			auto suffix    = projected.takeSuffix(20);
			projected.remove(10, 10);
			Row replacement;
			replacement.text                  = QStringLiteral("replacement");
			replacement.firstRuntimeLineIndex = 1010;
			projected.push_back(std::move(replacement));
			projected.appendSuffix(std::move(suffix), -9);
			QCOMPARE(projected.size(), qsizetype{2039});
			QCOMPARE(&std::as_const(projected).at(11), &std::as_const(original).at(20));
			QCOMPARE(projected.effectiveIndex(11), qint64{1011});
			auto shifted = projected.takeSuffix(100);
			Row  inserted;
			inserted.text                  = QStringLiteral("inserted");
			inserted.firstRuntimeLineIndex = 1100;
			projected.push_back(std::move(inserted));
			projected.appendSuffix(std::move(shifted), 1);
			projected.remove(0, 3);
			QCOMPARE(projected.effectiveIndex(98), qint64{1101});
			QCOMPARE(projected.effectiveIndex(98) - 1003, qint64{98});
			QCOMPARE(&std::as_const(projected).at(98), &std::as_const(original).at(109));
			auto copied     = projected;
			copied[98].text = QStringLiteral("isolated");
			QCOMPARE(std::as_const(copied).at(98).firstRuntimeLineIndex, qint64{1101});
			QCOMPARE(copied.effectiveIndex(98), qint64{1101});
			QCOMPARE(std::as_const(projected).at(98).text, QStringLiteral("109"));
			QCOMPARE(&std::as_const(copied).at(99), &std::as_const(projected).at(99));
			QCOMPARE(std::as_const(original).at(109).firstRuntimeLineIndex, qint64{1109});
			Lines owned;
			auto  ownedProjection = owned.project();
			for (int i = 0; i < 64; ++i)
			{
				Row row;
				row.firstRuntimeLineIndex = i;
				ownedProjection.push_back(std::move(row));
			}
			auto shared     = ownedProjection;
			shared[30].text = QStringLiteral("changed");
			QCOMPARE(&std::as_const(shared).at(31), &std::as_const(ownedProjection).at(31));
			QCOMPARE(std::as_const(ownedProjection).at(30).text, QString{});
			auto ownedSuffix = ownedProjection.takeSuffix(16);
			ownedProjection.appendSuffix(std::move(ownedSuffix), 5);
			QCOMPARE(ownedProjection.effectiveIndex(20), qint64{25});
			QCOMPARE(shared.effectiveIndex(20), qint64{20});
			auto biasedCopy     = ownedProjection;
			biasedCopy[20].text = QStringLiteral("normalized");
			QCOMPARE(std::as_const(biasedCopy).at(20).firstRuntimeLineIndex, qint64{25});
			QCOMPARE(&std::as_const(biasedCopy).at(21), &std::as_const(ownedProjection).at(21));
			auto emptySuffix = projected.takeSuffix(projected.size());
			projected.appendSuffix(std::move(emptySuffix), 100);
			QCOMPARE(projected.effectiveIndex(98), qint64{1101});
			Lines sentinelSource;
			Row   standalone;
			sentinelSource.push_back(std::move(standalone));
			auto sentinelProjection = sentinelSource.project();
			auto sentinel           = sentinelProjection.takeSuffix(0);
			sentinelProjection.appendSuffix(std::move(sentinel), 100);
			QCOMPARE(sentinelProjection.effectiveIndex(0), qint64{-1});
			QCOMPARE(sentinelProjection[0].firstRuntimeLineIndex, qint64{-1});
		}

		/** @brief Keeps the real renderer's unchanged suffix borrowed during a selection query. */
		void selectionProjectionRetainsUnchangedSuffix()
		{
			WorldRuntime runtime;
			WorldView    view;
			view.setRuntime(&runtime);
			runtime.beginOutputViewMutationBatch();
			for (int i = 0; i < 2000; ++i)
				runtime.addLine(QString::number(i), WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			view.setOutputSelection(2000, 2000, 1, 5);
			const auto  selection = view.m_nativeOutputSelection;
			const auto  revision  = view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			const auto *tail      = &std::as_const(view.m_nativeRenderModel->m_nativeRenderLineCache).last();
			runtime.beginOutputViewMutationBatch();
			const auto finish = qScopeGuard([&runtime] { runtime.endOutputViewMutationBatch(); });
			QVERIFY(runtime.writeLuaCallbackOutputAtLineAnchor(runtime.lines().at(20).lineNumber, 21, 1,
			                                                   false, QStringLiteral("inserted"),
			                                                   WorldRuntime::LineNote, {}, true));
			view.withCallbackOutputProjection(
			    [&](const WorldView::NativeOutputRenderLines &lines)
			    {
				    QCOMPARE(&lines.last(), tail);
				    QCOMPARE(lines.effectiveIndex(lines.size() - 1) -
					             view.m_nativeRenderModel->m_nativeRenderRuntimeIndexBase,
					         qint64{2000});
				    QCOMPARE(view.m_outputProjectionState->selection.start.line, 2000);
			    });
			QCOMPARE(view.callbackOutputSelectionBounds()[0], 2001);
			QCOMPARE(view.m_nativeOutputSelection.anchor.line, selection.anchor.line);
			QCOMPARE(view.m_nativeOutputSelection.renderRevision, selection.renderRevision);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, revision);
		}

		/** @brief Defines ordinary and composite rows in repeated full-buffer append/trim coverage. */
		void pendingProjectionMatchesCappedBufferRebuild_data()
		{
			QTest::addColumn<bool>("composite");
			QTest::newRow("ordinary-lines") << false;
			QTest::newRow("merged-lines") << true;
		}

		/** @brief Checks repeated pending queries and publication against a fresh rebuild at the buffer limit. */
		void pendingProjectionMatchesCappedBufferRebuild()
		{
			QFETCH(bool, composite);
			WorldRuntime runtime;
			runtime.setWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("64"));
			WorldView view;
			view.setRuntime(&runtime);
			runtime.beginOutputViewMutationBatch();
			for (int i = 0; i < 64; ++i)
				runtime.addLine(QStringLiteral("seed %1 ").arg(i), WorldRuntime::LineOutput,
				                !composite || i % 2 == 1);
			runtime.endOutputViewMutationBatch();
			const int rebuilds = view.m_nativeRenderCacheSoftRebuilds;
			for (int cycle = 0; cycle < 12; ++cycle)
			{
				const int count = sizeToInt(view.nativeOutputRenderLines().size());
				runtime.beginOutputViewMutationBatch();
				view.setOutputSelection(count, count, 1, 200);
				runtime.endOutputViewMutationBatch();
				QVERIFY(!view.m_nativeOutputSelection.usesPendingOutputCoordinates);
				const auto revision = view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
				const auto base     = view.m_nativeRenderModel->m_nativeRenderRuntimeIndexBase;
				runtime.beginOutputViewMutationBatch();
				auto finish = qScopeGuard([&runtime] { runtime.endOutputViewMutationBatch(); });
				QVERIFY(runtime.writeLuaCallbackOutputAtLineAnchor(
				    runtime.lines().at(30).lineNumber, 31, 1, false, QStringLiteral("middle %1").arg(cycle),
				    WorldRuntime::LineNote, {}, true));
				runtime.addLine(QStringLiteral("tail %1 ").arg(cycle), WorldRuntime::LineOutput, false);
				runtime.addLine(QStringLiteral("end %1").arg(cycle), WorldRuntime::LineOutput, true);
				QCOMPARE(runtime.lines().size(), qsizetype{64});
				WorldRuntime referenceRuntime;
				referenceRuntime.replaceOutputLines(runtime.lines());
				WorldView reference;
				reference.setRuntime(&referenceRuntime);
				const auto &expected = reference.nativeOutputRenderLines();
				for (int query = 0; query < 2; ++query)
				{
					view.withCallbackOutputProjection(
					    [&](const WorldView::NativeOutputRenderLines &lines)
					    {
						    QCOMPARE(lines.size(), expected.size());
						    for (qsizetype i = 0; i < lines.size(); ++i)
						    {
							    QCOMPARE(lines.at(i).text, expected.at(i).text);
							    QCOMPARE(WorldView::nativeRuntimeLineNumbers(lines.at(i)),
								         WorldView::nativeRuntimeLineNumbers(expected.at(i)));
							    QCOMPARE(lines.effectiveIndex(i) -
								             view.m_nativeRenderModel->m_nativeRenderRuntimeIndexBase,
								         expected.effectiveIndex(i) -
								             reference.m_nativeRenderModel->m_nativeRenderRuntimeIndexBase);
						    }
					    });
					QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, revision);
					QCOMPARE(view.m_nativeRenderModel->m_nativeRenderRuntimeIndexBase, base);
				}
				view.setOutputSelection(sizeToInt(expected.size()), sizeToInt(expected.size()), 1, 200);
				view.copySelection();
				QCOMPARE(QGuiApplication::clipboard()->text(), expected.last().text);
				runtime.endOutputViewMutationBatch();
				finish.dismiss();
				QCOMPARE(view.outputLines(), reference.outputLines());
				QCOMPARE(view.outputSelectionText(), expected.last().text);
				QCOMPARE(view.m_nativeRenderCacheSoftRebuilds, rebuilds);
			}
		}

		/** @brief Validates selection source identity after another edit of unpublished output. */
		void pendingSelectionSurvivesRepeatedProjectionRevision()
		{
			WorldRuntime runtime;
			WorldView    view;
			view.setRuntime(&runtime);
			runtime.beginOutputViewMutationBatch();
			for (int i = 0; i < 100; ++i)
				runtime.addLine(QStringLiteral("line %1").arg(i), WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			const auto revision = view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			runtime.beginOutputViewMutationBatch();
			auto finish = qScopeGuard([&runtime] { runtime.endOutputViewMutationBatch(); });
			QVERIFY(runtime.writeLuaCallbackOutputAtLineAnchor(runtime.lines().at(20).lineNumber, 21, 1,
			                                                   false, QStringLiteral("inserted one"),
			                                                   WorldRuntime::LineNote, {}, true));
			view.setOutputSelection(101, 101, 1, 8);
			QVERIFY(runtime.writeLuaCallbackOutputAtLineAnchor(runtime.lines().at(30).lineNumber, 31, 1,
			                                                   false, QStringLiteral("inserted two"),
			                                                   WorldRuntime::LineNote, {}, true));
			const auto bounds = view.callbackOutputSelectionBounds();
			QCOMPARE(bounds[0], 102);
			QCOMPARE(bounds[2], 102);
			view.copySelection();
			QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("line 99"));
			view.copySelectionAsHtml();
			QVERIFY(QGuiApplication::clipboard()->mimeData()->html().contains(QStringLiteral("line 99")));
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, revision);
			view.setOutputSelection(bounds[0], bounds[2], 1, 8);
			runtime.endOutputViewMutationBatch();
			finish.dismiss();
			QCOMPARE(view.m_nativeOutputSelection.start.line, 101);
			QCOMPARE(view.m_nativeOutputSelection.end.line, 101);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("line 99"));
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QVERIFY(!view.m_nativeOutputSelection.usesPendingOutputCoordinates);
		}

		/** @brief Keeps pending selection queries out of the published render cache. */
		void callbackSelectionProjectionDoesNotPublishPendingRenderRows()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldRuntime *const        runtime = runtimeForTest();
			WorldView                  view;
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("seed"), true);
			QTRY_COMPARE(view.outputLines(), QStringList{QStringLiteral("seed")});
			view.setOutputSelection(1, 1, 1, 5);
			const auto revision = view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			runtime->beginOutputViewMutationBatch();
			auto finish = qScopeGuard(
			    [runtime]
			    {
				    runtime->markIncomingLineLuaContextCommitted();
				    runtime->endIncomingLineLuaContext();
				    runtime->endOutputViewMutationBatch();
			    });
			runtime->beginIncomingLineLuaContext(QStringLiteral("pending"), WorldRuntime::LineOutput, {});
			QVERIFY(runtime->reserveIncomingLineLuaContextInBuffer());
			const auto captured = runtime->luaCallbackSnapshotForBridgedCall();
			QVERIFY(captured && captured->commandUiPresentation);
			QCOMPARE(captured->commandUiPresentation->state.outputSelectionStartLine, 1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, revision);
			QCOMPARE(view.outputLines(), QStringList{QStringLiteral("seed")});
			const auto selectionChanged = connect(&view, &WorldView::outputSelectionChanged, &view,
			                                      [&view] { QVERIFY(!view.m_outputProjectionActive); });
			view.setOutputSelection(2, 2, 1, 8);
			view.copySelection();
			QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("pending"));
			view.copySelectionAsHtml();
			QVERIFY(QGuiApplication::clipboard()->mimeData()->html().contains(QStringLiteral("pending")));
			const auto selected = view.callbackOutputSelectionBounds();
			QCOMPARE(selected[0], 2);
			QCOMPARE(selected[2], 2);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, revision);
			static_cast<void>(view.grab());
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCache.size(), qsizetype{1});
			runtime->markIncomingLineLuaContextCommitted();
			runtime->endIncomingLineLuaContext();
			runtime->endOutputViewMutationBatch();
			finish.dismiss();
			QTRY_COMPARE(view.outputSelectionText(), QStringLiteral("pending"));
			QCOMPARE(view.outputSelectionStartLine(), 2);
			QObject::disconnect(selectionChanged);
		}

		/** @brief Keeps an older ready frame from consuming a later partial prompt's announcement. */
		void completedPresentationRetainsPendingPartialAnnouncement()
		{
			qmudInstallWorldOutputAccessibility();
			WorldRuntime runtime;
			QMudNativePluginRegistry::setQtAccessibilitySpeechEnabled(&runtime, true);
			WorldView view;
			view.resize(760, 460);
			view.setRuntime(&runtime);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QVERIFY(QAccessible::queryAccessibleInterface(findNativeOutputCanvas(view)));
			ScopedAccessibleUpdateCapture capture;
			runtime.addLine(QStringLiteral("seed"), WorldRuntime::LineOutput, true);
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 1);
			g_accessibleAnnouncementRecords.clear();
			runtime.beginOutputViewMutationBatch();
			runtime.addLine(QStringLiteral("ready"), WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			runtime.beginOutputViewMutationBatch();
			auto finish = qScopeGuard([&runtime] { runtime.endOutputViewMutationBatch(); });
			view.updatePartialOutputText(QStringLiteral("pending"));
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constFirst().message, QStringLiteral("ready"));
			QCOMPARE(view.outputLines(), (QStringList{QStringLiteral("seed"), QStringLiteral("ready")}));
			runtime.endOutputViewMutationBatch();
			finish.dismiss();
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 2);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("pending"));
		}

		/** @brief Exercises clear/rebuild and view attachment while a newer output batch is unfinished. */
		void completedFramePaintsAcrossPendingReplacement_data()
		{
			QTest::addColumn<bool>("clear");
			QTest::newRow("clear-then-append") << true;
			QTest::newRow("rebuild-then-append") << false;
		}

		/** @brief Publishes completed rows to primary and observer views without exposing pending replacements. */
		void completedFramePaintsAcrossPendingReplacement()
		{
			QFETCH(bool, clear);
			WorldRuntime runtime;
			WorldView    primary;
			WorldView    observer;
			primary.resize(760, 460);
			observer.resize(760, 460);
			primary.setRuntime(&runtime);
			observer.setRuntimeObserver(&runtime);
			primary.show();
			observer.show();
			runtime.addLine(QStringLiteral("seed"), WorldRuntime::LineOutput, true);
			QTRY_COMPARE(primary.outputLines(), QStringList{QStringLiteral("seed")});
			runtime.beginOutputViewMutationBatch();
			runtime.addLine(QStringLiteral("ready"), WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			runtime.beginOutputViewMutationBatch();
			auto              finish = qScopeGuard([&runtime] { runtime.endOutputViewMutationBatch(); });
			const QStringList completed{QStringLiteral("seed"), QStringLiteral("ready")};
			if (clear)
				runtime.deleteOutput();
			else
			{
				WorldRuntime::LineEntry replacement;
				replacement.text       = QStringLiteral("replacement");
				replacement.flags      = WorldRuntime::LineOutput;
				replacement.lineNumber = 100;
				replacement.hardReturn = true;
				runtime.replaceOutputLines(QVector<WorldRuntime::LineEntry>{replacement});
			}
			runtime.addLine(QStringLiteral("pending"), WorldRuntime::LineOutput, true);
			QVERIFY(findNativeOutputCanvas(primary));
			QVERIFY(findNativeOutputCanvas(observer));
			QTRY_COMPARE(
			    findNativeOutputCanvas(primary)->property("qmud_native_plain_tail_lines").toStringList(),
			    completed);
			QTRY_COMPARE(
			    findNativeOutputCanvas(observer)->property("qmud_native_plain_tail_lines").toStringList(),
			    completed);
			primary.requestDrawOutputWindowNotification();
			primary.dispatchPendingDrawOutputWindowNotification();
			QVERIFY(primary.m_drawViewportNotificationPending);
			QVERIFY(!primary.m_drawNotifyQueued);
			WorldView attached;
			attached.resize(760, 460);
			attached.setRuntimeObserver(&runtime);
			attached.show();
			QCOMPARE(attached.outputLines(), completed);
			static_cast<void>(attached.grab());
			QCOMPARE(
			    findNativeOutputCanvas(attached)->property("qmud_native_plain_tail_lines").toStringList(),
			    completed);
			runtime.endOutputViewMutationBatch();
			finish.dismiss();
			const QStringList final =
			    clear ? QStringList{QStringLiteral("pending")}
				      : QStringList{QStringLiteral("replacement"), QStringLiteral("pending")};
			QTRY_COMPARE(primary.outputLines(), final);
			QTRY_COMPARE(observer.outputLines(), final);
			QTRY_COMPARE(attached.outputLines(), final);
		}

#ifdef QMUD_ENABLE_LUA_SCRIPTING
		/** @brief Lua saves and rendered output progress during blocked I/O; final state seals once. */
		void pluginSaveStormKeepsOutputResponsiveAndSealsOnce()
		{
			PluginStateTestDirectory directory(QDir::current().filePath(QStringLiteral("view-save-XXXXXX")));
			QVERIFY(directory.isValid());
			const QString pluginId = QStringLiteral("1234567890abcdef12345678");
			const QString statePath =
			    QDir(directory.path())
			        .filePath(QStringLiteral("world-") + pluginId + QStringLiteral("-state.xml"));
			auto                          &service = PluginStatePersistence::instance();
			QSemaphore                     started, release;
			bool                           first = true;
			PluginStatePersistence::Writer original;
			original = PluginStatePersistenceTestAccess::replaceWriter(
			    service,
			    [&](const PluginStatePersistence::Snapshot &snapshot, QString &error)
			    {
				    if (snapshot.targetFilePath == statePath && first)
				    {
					    first = false;
					    started.release();
					    release.acquire();
				    }
				    return original(snapshot, error);
			    });
			const auto restoreWriter = qScopeGuard(
			    [&]
			    { static_cast<void>(PluginStatePersistenceTestAccess::replaceWriter(service, original)); });
			const auto unblock = qScopeGuard([&] { release.release(); });
			WorldView  view;
			view.resize(640, 480);
			view.show();
			auto runtime = std::make_unique<WorldRuntime>();
			runtime->setStartupDirectory(QDir::currentPath());
			runtime->setStateFilesDirectory(directory.path());
			runtime->setWorldAttribute(QStringLiteral("id"), QStringLiteral("world"));
			view.setRuntime(runtime.get());
			auto                 engine = QSharedPointer<LuaCallbackEngine>::create();
			WorldRuntime::Plugin plugin;
			plugin.attributes.insert(QStringLiteral("id"), pluginId);
			plugin.enabled   = true;
			plugin.saveState = true;
			plugin.lua       = engine;
			WorldRuntimeTestAccess::plugins(*runtime).push_back(plugin);
			WorldRuntimeTestAccess::commitPluginStructure(*runtime);
			LuaEngineObservedInitializationRequest initialization;
			initialization.engine              = engine.data();
			initialization.workerLifetimeOwner = engine;
			initialization.runtime             = runtime.get();
			initialization.pluginId            = pluginId;
			initialization.pluginName          = pluginId;
			initialization.scriptText          = QStringLiteral(R"lua(
local saves, closes = 0, 0
function OnPluginEnable()
  for i = 1, 5 do
    assert(SetVariable("Value", tostring(i)) == 0)
    local status, request_id = SaveState()
    assert(status == 0 and request_id == nil)
    Note("step-" .. i)
  end
  SetVariable("Value", "unsaved")
end
function OnPluginSaveState()
  saves = saves + 1
  SetVariable("saves", tostring(saves))
  SetVariable("saved_value", GetVariable("value"))
end
function OnPluginClose()
  closes = closes + 1
  SetVariable("closes", tostring(closes))
  SetVariable("Value", "closed")
end
function OnPluginAsyncResult()
  SetVariable("unexpected_result", "yes")
end
)lua");
			WorldRuntimeTestAccess::dispatchInitializeLuaEnginesWithObservedCallbacks(*runtime,
			                                                                          {initialization}, true);
			LuaBatchDispatchRequest request;
			request.kind          = LuaBatchDispatchKind::NoArgs;
			request.callbackEvent = LuaCallbackEvent::Enable;
			request.functionName  = QStringLiteral("OnPluginEnable");
			request.engines       = {engine};
			static_cast<void>(WorldRuntimeTestAccess::queuePluginCallbackDispatchResult(*runtime, request));
			QVERIFY(started.tryAcquire(1, 5000));
			QCOMPARE(runtime->pluginVariableValue(pluginId, QStringLiteral("saves")), QStringLiteral("5"));
			QCOMPARE(runtime->pluginVariableValue(pluginId, QStringLiteral("value")),
			         QStringLiteral("unsaved"));
			QCOMPARE(runtime->pluginVariableValue(pluginId, QStringLiteral("saved_value")),
			         QStringLiteral("5"));
			bool guiProgress = false;
			QTimer::singleShot(0, &view, [&] { guiProgress = true; });
			QCoreApplication::processEvents();
			QVERIFY(guiProgress);
			QVERIFY(!view.grab().isNull());
			QVERIFY(std::ranges::any_of(runtime->lines(), [](const auto &line)
			                            { return line.text.contains(QStringLiteral("step-5")); }));
			QVERIFY(runtime->pluginVariableValue(pluginId, QStringLiteral("unexpected_result")).isEmpty());
			release.release();
			service.flush(statePath);
			QFile stateFile(statePath);
			QVERIFY(stateFile.open(QIODevice::ReadOnly));
			QVERIFY(stateFile.readAll().contains("name=\"Value\">5</variable>"));
			stateFile.close();
			runtime->finalizePluginStateForClose();
			runtime->finalizePluginStateForClose();
			QVERIFY(runtime->isSessionStateOutputBufferSealed());
			QCOMPARE(runtime->pluginVariableValue(pluginId, QStringLiteral("closes")), QStringLiteral("1"));
			QCOMPARE(runtime->pluginVariableValue(pluginId, QStringLiteral("saves")), QStringLiteral("6"));
			runtime->setPluginVariableValue(pluginId, QStringLiteral("Value"), QStringLiteral("after-seal"));
			QCOMPARE(runtime->savePluginState(pluginId, true), eOK);
			runtime.reset();
			service.flush(statePath);
			QVERIFY(stateFile.open(QIODevice::ReadOnly));
			const QByteArray finalState = stateFile.readAll();
			QVERIFY(finalState.contains("name=\"Value\">closed</variable>"));
			QVERIFY(finalState.contains("name=\"saves\">6</variable>"));
			QVERIFY(finalState.contains("name=\"closes\">1</variable>"));
			QVERIFY(!finalState.contains("after-seal"));
		}
#endif

		void parseColorNamedAndHex()
		{
			QCOMPARE(WorldView::parseColor(QStringLiteral("red")), QColor(Qt::red));
			QCOMPARE(WorldView::parseColor(QStringLiteral("#112233")), QColor(QStringLiteral("#112233")));
		}

		void parseColorFallbackOnInvalid()
		{
			const QColor invalid = WorldView::parseColor(QStringLiteral("not-a-colour"));
			QVERIFY(!invalid.isValid());
		}

		void mapFontWeightClampsToQtEnum()
		{
			QCOMPARE(WorldView::mapFontWeight(100), QFont::Normal);
			QCOMPARE(WorldView::mapFontWeight(499), QFont::Normal);
			QCOMPARE(WorldView::mapFontWeight(500), QFont::Medium);
			QCOMPARE(WorldView::mapFontWeight(600), QFont::DemiBold);
			QCOMPARE(WorldView::mapFontWeight(700), QFont::Bold);
			QCOMPARE(WorldView::mapFontWeight(-10), QFont::Normal);
			QCOMPARE(WorldView::mapFontWeight(1000), QFont::Bold);
		}

		void rendererBenchmark_data()
		{
			QTest::addColumn<QString>("scenario");

			QTest::newRow("sustained-native") << QStringLiteral("sustained");
			QTest::newRow("split-native") << QStringLiteral("split");
			QTest::newRow("fade-native") << QStringLiteral("fade");
		}

		void rendererBenchmark()
		{
			QFETCH(QString, scenario);

			resetTestState();

			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));
			if (scenario == QStringLiteral("split"))
				setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			if (scenario == QStringLiteral("fade"))
			{
				setTestWorldAttribute(QStringLiteral("fade_output_buffer_after_seconds"),
				                      QStringLiteral("1"));
				setTestWorldAttribute(QStringLiteral("fade_output_opacity_percent"), QStringLiteral("40"));
				setTestWorldAttribute(QStringLiteral("fade_output_seconds"), QStringLiteral("8"));
			}

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			if (scenario == QStringLiteral("split"))
			{
				for (int i = 0; i < 320; ++i)
					runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-primer-%1").arg(i),
					                                            true);
				QCoreApplication::processEvents();

				QTextBrowser *browser = findVisibleOutputBrowser(view);
				QVERIFY(browser);
				const QPointF localPos(browser->viewport()->rect().center());
				const QPointF globalPos(browser->viewport()->mapToGlobal(localPos.toPoint()));
				QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
				                      Qt::NoModifier, Qt::NoScrollPhase, false);
				QCoreApplication::sendEvent(browser->viewport(), &wheelUp);
				QCoreApplication::processEvents();
				QTRY_VERIFY(view.isScrollbackSplitActive());
			}

			const QVector<WorldRuntime::LineEntry> fadeLines =
			    (scenario == QStringLiteral("fade"))
			        ? makeBenchmarkLines(QStringLiteral("fade-bench"), 1800, true)
			        : QVector<WorldRuntime::LineEntry>();

			QBENCHMARK_ONCE
			{
				if (scenario == QStringLiteral("sustained"))
				{
					for (int i = 0; i < 1400; ++i)
						runtimeOutputForTest(view).appendOutputText(
						    QStringLiteral("sustained-bench-%1").arg(i), true);
				}
				else if (scenario == QStringLiteral("split"))
				{
					for (int i = 0; i < 900; ++i)
						runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-bench-%1").arg(i),
						                                            true);
				}
				else
					runtimeForTest()->replaceOutputLines(fadeLines);
			}

			QCoreApplication::processEvents();
			if (scenario == QStringLiteral("fade"))
				QVERIFY(view.outputLines().contains(QStringLiteral("fade-bench-00000")));
			else
				QVERIFY(!view.outputLines().isEmpty());

			resetTestState();
		}

		/**
		 * @brief Verifies disabled fading creates no timer and performs no logical render transformations.
		 */
		void disabledFadeHasNoTimerOrRenderModelWork()
		{
			resetTestState();
			WorldView view;
			view.resize(640, 320);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeForTest()->addLine(QStringLiteral("fade scheduling line"), WorldRuntime::LineOutput, true);
			QCoreApplication::processEvents();

			QVERIFY(!view.m_fadeEnabled);
			QVERIFY(!view.m_fadeTimer);

			setTestWorldAttribute(QStringLiteral("fade_output_buffer_after_seconds"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("fade_output_seconds"), QStringLiteral("8"));
			setTestWorldAttribute(QStringLiteral("fade_output_opacity_percent"), QStringLiteral("100"));
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();
			QVERIFY(!view.m_fadeEnabled);
			QVERIFY(!view.m_fadeTimer);

			setTestWorldAttribute(QStringLiteral("fade_output_opacity_percent"), QStringLiteral("40"));
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();
			QVERIFY(view.m_fadeEnabled);
			QTRY_VERIFY(view.m_fadeTimer && view.m_fadeTimer->isActive());
			const quint64 transformationsBefore = view.m_nativeRenderModel->transformationCount;
			QVERIFY(QMetaObject::invokeMethod(view.m_fadeTimer, "timeout", Qt::DirectConnection));
			QCoreApplication::processEvents();
			QCOMPARE(view.m_nativeRenderModel->transformationCount, transformationsBefore);

			resetTestState();
		}

		void nativeLayoutHeightIndexRangeUpdateMaintainsBlockSums()
		{
			WorldView::NativeLayoutHeightIndex heightIndex;
			constexpr int                      blockSize   = WorldView::NativeLayoutHeightIndex::kBlockSize;
			constexpr int                      lineCount   = blockSize * 2 + 17;
			constexpr qreal                    lineAdvance = 10.0;
			PagedIndexedRingBuffer<WorldView::NativeLayoutSlot> layoutSlots;
			layoutSlots.assign(lineCount, WorldView::NativeLayoutSlot{});
			for (int line = 0; line < lineCount; ++line)
				layoutSlots[line].visualRows = 1;

			heightIndex.assign(lineCount, WorldView::NativeRowAdvance{1000});
			QCOMPARE(heightIndex.totalHeight(), static_cast<qreal>(lineCount) * lineAdvance);

			for (int line = 8; line < 14; ++line)
				layoutSlots[line].visualRows = 2;
			heightIndex.setLayoutSlotRowRange(8, 14, layoutSlots);
			QCOMPARE(heightIndex.heightAt(7), lineAdvance);
			QCOMPARE(heightIndex.heightAt(8), lineAdvance * 2.0);
			QCOMPARE(heightIndex.prefixHeightAt(14), (static_cast<qreal>(14) + 6.0) * lineAdvance);

			const qreal afterSingleBlockUpdate = heightIndex.totalHeight();
			heightIndex.setLayoutSlotRowRange(8, 14, layoutSlots);
			QCOMPARE(heightIndex.totalHeight(), afterSingleBlockUpdate);

			for (int line = blockSize - 2; line < blockSize + 3; ++line)
				layoutSlots[line].visualRows = 3;
			heightIndex.setLayoutSlotRowRange(blockSize - 2, blockSize + 3, layoutSlots);
			QCOMPARE(heightIndex.heightAt(blockSize - 3), lineAdvance);
			QCOMPARE(heightIndex.heightAt(blockSize - 2), lineAdvance * 3.0);
			QCOMPARE(heightIndex.heightAt(blockSize + 2), lineAdvance * 3.0);

			for (int line = blockSize + 10; line < blockSize + 14; ++line)
				layoutSlots[line].visualRows = 4;
			heightIndex.setLayoutSlotRowRange(blockSize + 11, blockSize + 13, layoutSlots);
			QCOMPARE(heightIndex.heightAt(blockSize + 10), lineAdvance);
			QCOMPARE(heightIndex.heightAt(blockSize + 11), lineAdvance * 4.0);
			QCOMPARE(heightIndex.heightAt(blockSize + 12), lineAdvance * 4.0);
			QCOMPARE(heightIndex.heightAt(blockSize + 13), lineAdvance);

			qreal expectedTotal = static_cast<qreal>(lineCount) * lineAdvance;
			expectedTotal += 6.0 * lineAdvance;
			expectedTotal += 5.0 * 2.0 * lineAdvance;
			expectedTotal += 2.0 * 3.0 * lineAdvance;
			QCOMPARE(heightIndex.totalHeight(), expectedTotal);
			QCOMPARE(heightIndex.lineAtY(heightIndex.prefixHeightAt(blockSize + 12)), blockSize + 12);
		}

		void nativeLayoutHeightIndexRemoveFrontMaintainsBlockSums()
		{
			WorldView::NativeLayoutHeightIndex heightIndex;
			constexpr int                      blockSize   = WorldView::NativeLayoutHeightIndex::kBlockSize;
			constexpr int                      lineCount   = blockSize * 3 + 19;
			constexpr qreal                    lineAdvance = 10.0;
			heightIndex.assign(lineCount, WorldView::NativeRowAdvance{1000});
			heightIndex.removeFront(blockSize + 7);

			constexpr int expectedCount = lineCount - blockSize - 7;
			QCOMPARE(sizeToInt(heightIndex.size()), expectedCount);
			QCOMPARE(heightIndex.totalHeight(), static_cast<qreal>(expectedCount) * lineAdvance);
			QCOMPARE(heightIndex.prefixHeightAt(17), 17.0 * lineAdvance);
			QCOMPARE(heightIndex.lineAtY(heightIndex.prefixHeightAt(blockSize + 3)), blockSize + 3);

			heightIndex.removeFront(blockSize - 11);
			constexpr int secondExpectedCount = expectedCount - blockSize + 11;
			QCOMPARE(sizeToInt(heightIndex.size()), secondExpectedCount);
			QCOMPARE(heightIndex.totalHeight(), static_cast<qreal>(secondExpectedCount) * lineAdvance);
			QCOMPARE(heightIndex.prefixHeightAt(secondExpectedCount), heightIndex.totalHeight());
		}

		/** @brief Supplies exact geometry bases for mixed row-count mutations. */
		void nativeLayoutHeightIndexMixedMutations_data()
		{
			QTest::addColumn<qint64>("advanceUnits");
			QTest::newRow("quarter-unit") << qint64{25};
			QTest::newRow("decimal-unit") << qint64{10};
			QTest::newRow("reported-spacing") << qint64{1313};
		}

		/** @brief Checks exact row mutations and canonical pixel lookups against a flat boundary oracle. */
		void nativeLayoutHeightIndexMixedMutations()
		{
			QFETCH(qint64, advanceUnits);
			WorldView::NativeLayoutHeightIndex index;
			WorldView::NativeLayoutHeightIndex other;
			QVector<int>                       expected;
			QVector<int>                       otherExpected;
			qint64                             basis      = advanceUnits;
			qint64                             otherBasis = advanceUnits + 7;
			index.assign(0, {basis});
			other.assign(0, {otherBasis});
			quint32 state = 0x514d5544U;
			auto    next  = [&state](const int bound)
			{
				state = state * 1664525U + 1013904223U;
				return static_cast<int>(state % static_cast<quint32>(bound));
			};
			auto verify = [](const WorldView::NativeLayoutHeightIndex &actual, const QVector<int> &rows,
			                 const qint64 units)
			{
				QCOMPARE(actual.size(), rows.size());
				QCOMPARE(actual.isEmpty(), rows.isEmpty());
				QCOMPARE(actual.rowAdvance().hundredths, units);
				QVector<qreal> ends;
				qint64         total = 0;
				for (const int count : rows)
				{
					total += count;
					ends.push_back((static_cast<qreal>(total) * static_cast<qreal>(units)) / 100.0);
				}
				auto expectedLine = [&ends](const qreal y)
				{
					if (ends.isEmpty())
						return 0;
					const qreal bounded = qBound<qreal>(0.0, y, ends.constLast());
					if (bounded >= ends.constLast())
						return sizeToInt(ends.size()) - 1;
					return static_cast<int>(std::ranges::upper_bound(std::as_const(ends), bounded) -
					                        ends.cbegin());
				};
				qint64    prefix = 0;
				const int stride = qMax(1, sizeToInt(rows.size()) / 64);
				for (int line = 0; line < sizeToInt(rows.size()); ++line)
				{
					QCOMPARE(actual.rowCountAt(line), rows.at(line));
					if (line % stride == 0 || line + 1 == rows.size())
					{
						QCOMPARE(actual.rowPrefixAt(line), prefix);
						const qreal y = (static_cast<qreal>(prefix) * static_cast<qreal>(units)) / 100.0;
						QCOMPARE(actual.prefixHeightAt(line), y);
						for (const qreal point :
						     {y, std::nextafter(y, -std::numeric_limits<qreal>::infinity()),
						      std::nextafter(y, std::numeric_limits<qreal>::infinity()), std::floor(y),
						      std::ceil(y)})
							QCOMPARE(actual.lineAtY(point), expectedLine(point));
					}
					prefix += rows.at(line);
				}
				QCOMPARE(actual.rowPrefixAt(sizeToInt(rows.size())), total);
				QCOMPARE(actual.totalHeight(), ends.isEmpty() ? 0.0 : ends.constLast());
				QCOMPARE(actual.lineAtY(actual.totalHeight()), qMax(0, sizeToInt(rows.size()) - 1));
				QCOMPARE(actual.rowCountAt(-1), 0);
				QCOMPARE(actual.rowCountAt(sizeToInt(rows.size())), 0);
				QCOMPARE(actual.prefixHeightAt(-1), 0.0);
				int           first = 0;
				QVector<bool> live(actual.m_blockCapacity, false);
				for (int block = 0; block < actual.m_blockCount; ++block)
				{
					const auto value = actual.blockAt(block);
					QVERIFY(value.lines > 0 && value.lines <= actual.kBlockSize);
					if (block > 0 && block + 1 < actual.m_blockCount)
						QVERIFY(value.lines >= actual.kMinimumBlockSize);
					qint64 sum = 0;
					for (int line = first; line < first + value.lines; ++line)
						sum += rows.at(line);
					QCOMPARE(value.rows, sum);
					QCOMPARE(actual.rowPrefixAt(first), actual.blockPrefix(block).rows);
					live[actual.blockSlot(block)] = true;
					first += value.lines;
				}
				QCOMPARE(first, sizeToInt(rows.size()));
				for (int slot = 0; slot < actual.m_blockCapacity; ++slot)
				{
					if (live.at(slot))
						continue;
					const auto value = actual.m_blockTree.at(actual.m_blockCapacity + slot);
					QCOMPARE(value.lines, 0);
					QCOMPARE(value.rows, qint64{0});
				}
			};
			for (int step = 0; step < 900; ++step)
			{
				const int count   = sizeToInt(expected.size());
				const int value   = next(34) - 2;
				const int bounded = qMax(0, value);
				switch (next(11))
				{
				case 0:
				{
					const int length = next(1025);
					basis            = advanceUnits + next(8);
					index.assign(length, {basis}, value);
					expected = QVector<int>(length, bounded);
					break;
				}
				case 1:
				{
					const int length = next(2049);
					index.resize(length, value);
					expected.resize(length);
					for (int line = count; line < length; ++line)
						expected[line] = bounded;
					break;
				}
				case 2:
				{
					const int removed = next(count + 1);
					index.removeFront(removed);
					expected.remove(0, removed);
					break;
				}
				case 3:
					if (count > 0)
					{
						const int line = next(count);
						index.setRowCount(line, value);
						expected[line] = bounded;
					}
					break;
				case 4:
					index.reserve(next(8193));
					break;
				case 5:
					index.append(value);
					expected.push_back(bounded);
					break;
				case 6:
					index.swap(other);
					expected.swap(otherExpected);
					std::swap(basis, otherBasis);
					break;
				case 7:
					index.clear();
					expected.clear();
					basis = 100;
					break;
				case 8:
					if (count > 0)
					{
						const int first = next(count);
						const int last  = first + next(count - first + 1);
						PagedIndexedRingBuffer<WorldView::NativeLayoutSlot> layoutRows;
						layoutRows.assign(count, WorldView::NativeLayoutSlot{});
						for (int line = first; line < last; ++line)
						{
							const int rows              = next(4) + 1;
							layoutRows[line].visualRows = rows;
							expected[line]              = rows;
						}
						index.setLayoutSlotRowRange(first, last, layoutRows);
					}
					break;
				default:
				{
					const int first    = next(count + 1);
					const int removed  = step % 3 == 0 ? count - first : next(count - first + 1);
					const int inserted = step % 3 == 1 ? removed : next(600);
					index.replace({first, removed, inserted, count - removed + inserted, value});
					expected.remove(first, removed);
					for (int line = 0; line < inserted; ++line)
						expected.insert(first + line, bounded);
					break;
				}
				}
				verify(index, expected, basis);
				if (QTest::currentTestFailed())
					return;
				verify(other, otherExpected, otherBasis);
				if (QTest::currentTestFailed())
					return;
			}
		}

		/** @brief Supplies small and profiled-scale full histories for repeated circular rotation. */
		void nativeLayoutHeightIndexFullHistoryRotation_data()
		{
			QTest::addColumn<int>("lineCount");
			QTest::addColumn<qint64>("advanceUnits");
			QTest::newRow("small") << 17 * 256 + 3 << qint64{125};
			QTest::newRow("profile-scale") << 1864 * 256 << qint64{1313};
		}

		/** @brief Verifies bounded work through individual evictions and complete circular wraps. */
		void nativeLayoutHeightIndexFullHistoryRotation()
		{
			QFETCH(int, lineCount);
			QFETCH(qint64, advanceUnits);
			WorldView::NativeLayoutHeightIndex index;
			index.assign(lineCount, {advanceUnits});
			const int capacity = index.m_blockCapacity;
			int       depth    = 1;
			for (int leaves = capacity; leaves > 1; leaves /= 2)
				++depth;
#ifndef NDEBUG
			const quint64 builds = index.m_blockTreeBuilds;
#endif
			const qreal totalHeight =
			    (static_cast<qreal>(lineCount) * static_cast<qreal>(advanceUnits)) / 100.0;
			for (int iteration = 0; iteration < capacity * 3; ++iteration)
			{
#ifndef NDEBUG
				const quint64 writes = index.m_blockTreeWrites;
#endif
				index.removeFront(256);
				index.resize(lineCount);
				QCOMPARE(index.size(), lineCount);
				QCOMPARE(index.totalHeight(), totalHeight);
				QCOMPARE(index.m_blockCapacity, capacity);
#ifndef NDEBUG
				QCOMPARE(index.m_blockTreeBuilds, builds);
				QVERIFY(index.m_blockTreeWrites - writes <= static_cast<quint64>(depth * 6));
#endif
				if (iteration % 127 == 0)
				{
#ifndef NDEBUG
					const quint64 queries = index.m_blockQueryNodes;
#endif
					QCOMPARE(index.lineAtY(index.prefixHeightAt(lineCount / 2)), lineCount / 2);
#ifndef NDEBUG
					QVERIFY(index.m_blockQueryNodes - queries <= static_cast<quint64>(depth * 12));
#endif
				}
			}
			for (int iteration = 0; iteration < 20000; ++iteration)
			{
#ifndef NDEBUG
				const quint64 writes = index.m_blockTreeWrites;
#endif
				index.removeFront(1);
				index.append(1);
				QCOMPARE(index.totalHeight(), totalHeight);
				QCOMPARE(index.m_blockCapacity, capacity);
#ifndef NDEBUG
				QCOMPARE(index.m_blockTreeBuilds, builds);
				QVERIFY(index.m_blockTreeWrites - writes <= static_cast<quint64>(depth * 2));
#endif
			}
		}

		/** @brief Checks that small replacements touch only their block ancestor paths. */
		void nativeLayoutHeightIndexLocalReplacementIsBounded()
		{
			WorldView::NativeLayoutHeightIndex index;
			constexpr int                      count = 1864 * 256;
			index.assign(count, {125});
			for (const int first : {count - 3, count / 2 - 2, 0})
			{
#ifndef NDEBUG
				const quint64 builds = index.m_blockTreeBuilds;
				const quint64 writes = index.m_blockTreeWrites;
#endif
				index.replace({first, 3, 3, count, 2});
				QCOMPARE(index.heightAt(first), 2.5);
				QCOMPARE(index.heightAt(first + 2), 2.5);
				QCOMPARE(index.lineAtY(index.prefixHeightAt(first + 1)), first + 1);
#ifndef NDEBUG
				QCOMPARE(index.m_blockTreeBuilds, builds);
				QVERIFY(index.m_blockTreeWrites - writes < 64);
#endif
			}
		}

		/** @brief Keeps canonical row boundaries invertible near the largest supported document row counts. */
		void nativeOutputRowAdvanceLargeOffsets()
		{
			constexpr qint64 totalRows = qint64{500000} * std::numeric_limits<int>::max();
			for (const qint64 units : {qint64{101}, qint64{1313}, qint64{1870}, qint64{429496729400}})
			{
				const WorldView::NativeRowAdvance advance{units};
				for (const qint64 row : {qint64{0}, qint64{1}, qint64{4600}, totalRows / 2, totalRows - 2})
				{
					const qreal y = advance.yForRows(row);
					QCOMPARE(advance.rowAtY(y, totalRows), row);
					if (row > 0)
						QCOMPARE(advance.rowAtY(std::nextafter(y, -std::numeric_limits<qreal>::infinity()),
						                        totalRows),
						         row - 1);
					QCOMPARE(
					    advance.rowAtY(std::nextafter(y, std::numeric_limits<qreal>::infinity()), totalRows),
					    row);
				}
			}
		}

		/** @brief Reproduces fractional-spacing capped output and checks painted rows and hit testing. */
		void fractionalLineSpacingCappedBoundaryRemainsVisible()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("5000"));
			setTestWorldAttribute(QStringLiteral("line_spacing"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("output_font_name"), QStringLiteral("DejaVu Sans Mono"));
			setTestWorldAttribute(QStringLiteral("output_font_height"), QStringLiteral("8"));
			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			runtimeForTest()->replaceOutputLines(
			    makeBenchmarkLines(QStringLiteral("fractional-probe"), 5000));
			QCoreApplication::processEvents();
			for (int i = 0; i < 9; ++i)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("fractional-next"), true);
				QCoreApplication::processEvents();
			}
			auto *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const auto advance = view.m_nativeLayoutHeightIndex.rowAdvance();
			QCOMPARE(advance.hundredths,
			         static_cast<qint64>(QFontMetrics(browser->font()).lineSpacing()) * 101);
			const qreal y = advance.yForRows(4600);
			QCOMPARE(view.nativeLayoutLineAtY(y), 4600);
			if (advance.hundredths == 1313)
				QCOMPARE(y, 60398.0);
			browser->verticalScrollBar()->setValue(static_cast<int>(y));
			QCoreApplication::processEvents();
			view.requestNativeOutputRepaint();
			view.m_nativeOutputCanvas->repaint();
			QVERIFY(!view.m_nativePrimaryPaintState.visibleLineIndexes.isEmpty());
			QCOMPARE(view.m_nativePrimaryPaintState.visibleLineIndexes.constFirst(), 4600);
			WorldView::NativeOutputPosition hit;
			QVERIFY(view.nativeOutputHitTest(reinterpret_cast<WrapTextBrowser *>(browser), {12, 0}, hit,
			                                 nullptr, nullptr, true));
			QCOMPARE(hit.line, 4600);
			// A DPI change must invalidate and rebuild the geometry through the existing path.
			QEvent changed(QEvent::DevicePixelRatioChange);
			QCoreApplication::sendEvent(&view, &changed);
			QCoreApplication::processEvents();
			view.m_nativeOutputCanvas->repaint();
			QCOMPARE(view.nativeLayoutLineAtY(y), 4600);
			QVERIFY(!view.m_nativePrimaryPaintState.visibleLineIndexes.isEmpty());
		}

		/** @brief Checks fractional wrapped-row boundaries through hit testing and character geometry. */
		void fractionalWrappedRowsUseCanonicalGeometry()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("line_spacing"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("output_font_name"), QStringLiteral("DejaVu Sans Mono"));
			setTestWorldAttribute(QStringLiteral("output_font_height"), QStringLiteral("8"));
			WorldView view;
			view.resize(360, 240);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			runtimeForTest()->replaceOutputLines({makeRuntimeLine(
			    QStringLiteral("wrapped words\n").repeated(2000), WorldRuntime::LineOutput, true, 1)});
			QCoreApplication::processEvents();
			auto *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QTextLayout *layout = view.nativeLayoutForLine(0);
			QVERIFY(layout);
			QVERIFY(layout->lineCount() > 103);
			const auto    advance  = view.m_nativeLayoutHeightIndex.rowAdvance();
			constexpr int rowIndex = 101;
			const qreal   rowY     = advance.yForRows(rowIndex);
			browser->verticalScrollBar()->setValue(static_cast<int>(std::floor(rowY)));
			QCoreApplication::processEvents();
			layout = view.nativeLayoutForLine(0);
			QVERIFY(layout);
			const QTextLine row     = layout->lineAt(rowIndex);
			const int       column  = row.textStart() + 2;
			const int       scrollY = browser->verticalScrollBar()->value();
			const int       x       = static_cast<int>(std::ceil(row.cursorToX(column)));
			const int       y       = static_cast<int>(std::ceil(rowY)) - scrollY;
			QVERIFY(browser->viewport()->rect().contains({x, y}));
			WorldView::NativeOutputPosition hit;
			QVERIFY(view.nativeOutputHitTest(reinterpret_cast<WrapTextBrowser *>(browser), {x, y}, hit,
			                                 nullptr, nullptr, true));
			QCOMPARE(hit.line, 0);
			QVERIFY(hit.column >= row.textStart());
			QVERIFY(hit.column < row.textStart() + row.textLength());
			QRect globalRect;
			QVERIFY(view.nativeOutputCharacterRect(reinterpret_cast<WrapTextBrowser *>(browser), {0, column},
			                                       globalRect));
			const QPoint localTop = browser->viewport()->mapFromGlobal(globalRect.topLeft());
			QCOMPARE(localTop.y(), static_cast<int>(std::floor(rowY - scrollY)));
			const QPoint localCenter = browser->viewport()->mapFromGlobal(globalRect.center());
			QVERIFY(view.nativeOutputHitTest(reinterpret_cast<WrapTextBrowser *>(browser), localCenter, hit,
			                                 nullptr, nullptr, true));
			QCOMPARE(hit.line, 0);
			QVERIFY(hit.column >= column && hit.column <= column + 1);
		}

		void nativeLayoutContentSaltTracksOnlyItsAuthoritativeKey()
		{
			WorldView                         view;
			WorldView::NativeOutputRenderLine line;
			line.text                   = QStringLiteral("layout salt cache");
			line.fadeTimestamp          = {};
			line.firstRuntimeLineNumber = 1;
			line.lastRuntimeLineNumber  = 1;
			line.flags                  = WorldRuntime::LineOutput;
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(line));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 360, 0,
			                              layoutFont);
			QCOMPARE(view.m_nativeLayoutContentSaltComputations, 1);
			const quint64 initialSalt = view.m_nativeLayoutCachedContentSalt;

			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 360, 0,
			                           layoutFont);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 360, 0,
			                           layoutFont);
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 420, 380, 0,
			                              layoutFont);
			QCOMPARE(view.m_nativeLayoutContentSaltComputations, 1);
			QCOMPARE(view.m_nativeLayoutCachedContentSalt, initialSalt);

			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadMutation, 1,
			                                       false, 0, 0, true);
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 420, 380, 0,
			                              layoutFont);
			QCOMPARE(view.m_nativeLayoutContentSaltComputations, 1);
			QCOMPARE(view.m_nativeLayoutCachedContentSalt, initialSalt);

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 420, 380, 10,
			                              layoutFont);
			QCOMPARE(view.m_nativeLayoutContentSaltComputations, 2);
			const quint64 spacedSalt = view.m_nativeLayoutCachedContentSalt;
			QVERIFY(spacedSalt != initialSalt);

			layoutFont.setPointSize(layoutFont.pointSize() + 1);
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 420, 380, 10,
			                              layoutFont);
			QCOMPARE(view.m_nativeLayoutContentSaltComputations, 3);
			const quint64 fontSalt = view.m_nativeLayoutCachedContentSalt;
			QVERIFY(fontSalt != spacedSalt);

			view.m_showBold = !view.m_showBold;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 420, 380, 10,
			                              layoutFont);
			QCOMPARE(view.m_nativeLayoutContentSaltComputations, 4);
			QVERIFY(view.m_nativeLayoutCachedContentSalt != fontSalt);
		}

		void nativeExactLayoutCacheIsBoundedAndRebuildsEvictedLayouts()
		{
			constexpr int lineCount = WorldView::kNativeExactLayoutCacheLimit * 2;
			WorldView     view;
			for (int index = 0; index < lineCount; ++index)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = QStringLiteral("bounded exact layout %1").arg(index);
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = index + 1;
				line.lastRuntimeLineNumber  = index + 1;
				line.flags                  = WorldRuntime::LineOutput;
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(line));
			}
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);

			QCOMPARE(view.m_nativeExactLayoutCache.count(), WorldView::kNativeExactLayoutCacheLimit);
			QVERIFY(!view.nativeLayoutForLine(0));
			QVERIFY(view.nativeLayoutForLine(lineCount - 1));
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(0).rowsExact), 1);
			const int   expectedRows              = view.m_nativeLayoutSlots.at(0).visualRows;
			const qreal expectedHeight            = view.m_nativeLayoutHeightIndex.heightAt(0);
			const int   measurementsBeforeRebuild = view.m_nativeLayoutRowMeasurements;

			static_cast<void>(view.ensureNativeLayoutRange(view.m_nativeRenderModel->m_nativeRenderLineCache,
			                                               0, 0, 400, 400, 0, layoutFont));

			QVERIFY(view.nativeLayoutForLine(0));
			QCOMPARE(view.m_nativeExactLayoutCache.count(), WorldView::kNativeExactLayoutCacheLimit);
			QCOMPARE(view.m_nativeLayoutSlots.at(0).visualRows, expectedRows);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(0), expectedHeight);
			QCOMPARE(view.m_nativeLayoutRowMeasurements, measurementsBeforeRebuild + 1);
		}

		void nativeLayoutAdvancesConsecutiveRenderDeltasWithoutReset()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("queued-delta-0"), 1));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("queued-delta-1"), 2));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("queued-delta-2"), 3));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 3);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const QTextLayout *const firstLayout                 = view.nativeLayoutForLine(0);
			const int                resetsBeforeDelta           = view.m_nativeLayoutCacheResets;
			const int                snapshotCapturesBeforeDelta = view.m_nativeExactLayoutSnapshotCaptures;
			const int                snapshotRestoresBeforeDelta = view.m_nativeExactLayoutSnapshotRestores;
			QVERIFY(firstLayout);

			int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("queued-delta-3"), 4));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::TailAppend,
			                                       oldLineCount);
			oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("queued-delta-4"), 5));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::TailAppend,
			                                       oldLineCount);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 5);
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBeforeDelta);
			QCOMPARE(view.m_nativeExactLayoutSnapshotCaptures, snapshotCapturesBeforeDelta);
			QCOMPARE(view.m_nativeExactLayoutSnapshotRestores, snapshotRestoresBeforeDelta);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 5);
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(0).rowsExact), 1);
			QCOMPARE(view.nativeLayoutForLine(0), firstLayout);
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(3).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(3)));
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(4).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(4)));
		}

		void hiddenNativeViewKeepsLayoutTopologyCurrentWithoutMeasurement()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("256"));

			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			for (int index = 0; index < 256; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("hidden-topology-primer-%1").arg(index), true);
			}

			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(initialLines.size()), 256);
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(initialLines, 400, 400, 0, layoutFont);
			makeNativeLayoutCacheExact(view, initialLines, 400, 400, 0, layoutFont);
			const QTextLayout *const retainedLayout = view.nativeLayoutForLine(200);
			const quint64            retainedKey =
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(200));
			QVERIFY(retainedLayout);
			const int resetsBeforeHiddenUpdates       = view.m_nativeLayoutCacheResets;
			const int measurementsBeforeHiddenUpdates = view.m_nativeLayoutRowMeasurements;

			view.hide();
			for (int index = 0; index < 128; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("hidden-topology-update-%1").arg(index), true);
				static_cast<void>(view.nativeOutputRenderLines());
				QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
				         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
				QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
				         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
				QCOMPARE(sizeToInt(view.m_nativeLayoutHeightIndex.size()),
				         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			}

			QCOMPARE(sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()), 256);
			QCOMPARE(view.m_nativeLayoutSlots.at(72).runtimeLineKey, retainedKey);
			QCOMPARE(view.nativeLayoutForLine(72), retainedLayout);
			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBeforeHiddenUpdates);
			QCOMPARE(view.m_nativeLayoutRowMeasurements, measurementsBeforeHiddenUpdates);

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.nativeLayoutForLine(72), retainedLayout);
			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBeforeHiddenUpdates);
			resetTestState();
		}

		void hiddenNativeViewEagerlyRefreshesScatteredLuaMutationMetadata()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("512"));

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();
			for (int index = 0; index < 256; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("hidden-lua-primer-%1").arg(index),
				                                            true);
			}

			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(initialLines.size()), 256);
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(initialLines, 400, 400, 0, layoutFont);
			makeNativeLayoutCacheExact(view, initialLines, 400, 400, 0, layoutFont);
			constexpr int            kRetainedOriginalIndex = 230;
			const QTextLayout *const retainedLayout = view.nativeLayoutForLine(kRetainedOriginalIndex);
			QVERIFY(retainedLayout);
			const int            resetsBefore       = view.m_nativeLayoutCacheResets;
			const int            measurementsBefore = view.m_nativeLayoutRowMeasurements;
			constexpr std::array anchorIndexes{15, 45, 75, 105, 135, 165, 195};
			QVector<qint64>      anchorLineNumbers;
			anchorLineNumbers.reserve(static_cast<qsizetype>(anchorIndexes.size()));
			for (const int anchorIndex : anchorIndexes)
				anchorLineNumbers.push_back(runtime->lines().at(anchorIndex).lineNumber);

			view.hide();
			const quint64 metadataRefreshesBefore = view.m_nativeLayoutMetadataRefreshes;
			for (int mutation = 0; mutation < sizeToInt(anchorLineNumbers.size()); ++mutation)
			{
				const QString insertedText =
				    QStringLiteral("hidden scattered lua mutation %1 ").arg(mutation) +
				    QStringLiteral("wide callback output ").repeated(24);
				const auto anchor = std::ranges::find(runtime->lines(), anchorLineNumbers.at(mutation),
				                                      &WorldRuntime::LineEntry::lineNumber);
				QVERIFY(anchor != runtime->lines().cend());
				const int anchorBufferIndex =
				    boundedSizeToInt(std::distance(runtime->lines().cbegin(), anchor)) + 1;
				runtime->beginOutputViewMutationBatch();
				const bool inserted = runtime->writeLuaCallbackOutputAtLineAnchor(
				    anchorLineNumbers.at(mutation), anchorBufferIndex, 1, false, insertedText,
				    WorldRuntime::LineNote, {}, true);
				runtime->endOutputViewMutationBatch();
				QVERIFY(inserted);

				const WorldView::NativeOutputRenderLines &currentLines = view.nativeOutputRenderLines();
				QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.kind,
				         WorldView::NativeRenderCacheDeltaKind::RuntimeRangeRestitch);
				QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.removedLineCount, 1);
				QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.insertedLineCount, 2);
				QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
				         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
				QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), sizeToInt(currentLines.size()));
				QCOMPARE(sizeToInt(view.m_nativeLayoutHeightIndex.size()), sizeToInt(currentLines.size()));
				const auto insertedLine =
				    std::ranges::find(currentLines, insertedText, &WorldView::NativeOutputRenderLine::text);
				QVERIFY(insertedLine != currentLines.cend());
				const int insertedIndex =
				    boundedSizeToInt(std::distance(currentLines.cbegin(), insertedLine));
				const WorldView::NativeLayoutSlot &slot = view.m_nativeLayoutSlots.at(insertedIndex);
				QCOMPARE(slot.runtimeLineKey, WorldView::nativeRuntimeLineKey(*insertedLine));
				QVERIFY(slot.visualRows > 1);
				QVERIFY(!view.nativeLayoutForLine(insertedIndex));
				QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(insertedIndex),
				         static_cast<qreal>(slot.visualRows) * view.m_nativeLayoutCachedRowAdvance.pixels());
				QCOMPARE(view.nativeLayoutForLine(kRetainedOriginalIndex + mutation + 1), retainedLayout);
				QCOMPARE(view.m_nativeLayoutMetadataRefreshes,
				         metadataRefreshesBefore + static_cast<quint64>((mutation + 1) * 2));
			}

			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
			QCOMPARE(view.m_nativeLayoutRowMeasurements, measurementsBefore);
			resetTestState();
		}

		void nativeLayoutTailAppendHeadMutationDirtyRangesRemainDisjoint()
		{
			WorldView::NativeRenderCacheDelta delta;
			delta.kind            = WorldView::NativeRenderCacheDeltaKind::TailAppend;
			delta.oldLineCount    = 8;
			delta.newLineCount    = 10;
			delta.tailLineMutated = true;
			delta.headLineMutated = true;

			const QVector<QPair<int, int>> dirtyRanges = WorldView::nativeLayoutDirtyRangesForDelta(delta);
			QVector<QPair<int, int>>       expectedRanges;
			expectedRanges.reserve(2);
			expectedRanges.push_back({0, 1});
			expectedRanges.push_back({7, 10});

			QCOMPARE(dirtyRanges, expectedRanges);
		}

		void nativeLayoutTailAppendHeadMutationPreservesMiddleLayouts_data()
		{
			QTest::addColumn<bool>("prepareStateFirst");

			QTest::newRow("direct-layout-finalization") << false;
			QTest::newRow("explicit-state-preparation") << true;
		}

		void nativeLayoutTailAppendHeadMutationPreservesMiddleLayouts()
		{
			QFETCH(bool, prepareStateFirst);

			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			constexpr int initialLineCount = 8;
			for (int index = 0; index < initialLineCount; ++index)
			{
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("head-tail-delta-old-%1").arg(index), index + 1));
			}
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const QTextLayout *const firstMiddleLayout = view.nativeLayoutForLine(2);
			const QTextLayout *const lastMiddleLayout  = view.nativeLayoutForLine(5);
			QVERIFY(firstMiddleLayout);
			QVERIFY(lastMiddleLayout);

			view.m_nativeRenderModel->m_nativeRenderLineCache[0] =
			    makeRenderLine(QStringLiteral("head-tail-delta-new-head"), 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache[initialLineCount - 1] =
			    makeRenderLine(QStringLiteral("head-tail-delta-new-old-tail"), initialLineCount);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("head-tail-delta-new-tail-0"), initialLineCount + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("head-tail-delta-new-tail-1"), initialLineCount + 2));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::TailAppend,
			                                       initialLineCount, true, 0, 0, true);

			if (prepareStateFirst)
			{
				QVERIFY(view.prepareNativeLayoutRangeState(view.m_nativeRenderModel->m_nativeRenderLineCache,
				                                           400, 400, 0, layoutFont));
				QVERIFY(view.m_nativeLayoutSlots.at(0).visualRows > 0);
				QVERIFY(view.m_nativeLayoutSlots.at(initialLineCount - 1).visualRows > 0);
				QVERIFY(view.m_nativeLayoutSlots.at(initialLineCount).visualRows > 0);
				QCOMPARE(view.nativeLayoutForLine(2), firstMiddleLayout);
				QCOMPARE(view.nativeLayoutForLine(5), lastMiddleLayout);
			}

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), initialLineCount + 2);
			QCOMPARE(view.nativeLayoutForLine(2), firstMiddleLayout);
			QCOMPARE(view.nativeLayoutForLine(5), lastMiddleLayout);
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(0).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(0)));
			QCOMPARE(view.m_nativeLayoutSlots.at(initialLineCount - 1).runtimeLineKey,
			         WorldView::nativeRuntimeLineKey(
			             view.m_nativeRenderModel->m_nativeRenderLineCache.at(initialLineCount - 1)));
			QCOMPARE(view.m_nativeLayoutSlots.at(initialLineCount).runtimeLineKey,
			         WorldView::nativeRuntimeLineKey(
			             view.m_nativeRenderModel->m_nativeRenderLineCache.at(initialLineCount)));
		}

		void nativePartialOverlayReplacementKeepsLayoutTopologyIncremental_data()
		{
			QTest::addColumn<bool>("lastRuntimeLineHasHardReturn");

			QTest::newRow("separate-partial-line") << true;
			QTest::newRow("partial-appended-to-open-line") << false;
		}

		void nativePartialOverlayReplacementKeepsLayoutTopologyIncremental()
		{
			QFETCH(bool, lastRuntimeLineHasHardReturn);

			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 3; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("partial-overlay-base-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::Standalone;
			view.m_nativeRenderModel->m_nativeCachedRuntimeLastHardReturn = lastRuntimeLineHasHardReturn;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const QTextLayout *const firstLayout = view.nativeLayoutForLine(0);
			QVERIFY(firstLayout);

			view.updatePartialOutputText(QStringLiteral("first partial"));
			const WorldView::NativeOutputRenderLines &firstPartialLines = view.nativeOutputRenderLines();
			const int expectedLineCount = lastRuntimeLineHasHardReturn ? 4 : 3;
			QCOMPARE(sizeToInt(firstPartialLines.size()), expectedLineCount);
			view.ensureNativeLayoutCaches(firstPartialLines, 400, 400, 0, layoutFont);

			const quint64 revisionBeforeReplacement =
			    view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			const int resetsBeforeReplacement           = view.m_nativeLayoutCacheResets;
			const int snapshotCapturesBeforeReplacement = view.m_nativeExactLayoutSnapshotCaptures;
			const int snapshotRestoresBeforeReplacement = view.m_nativeExactLayoutSnapshotRestores;
			view.updatePartialOutputText(QStringLiteral("second partial"));
			const WorldView::NativeOutputRenderLines &secondPartialLines = view.nativeOutputRenderLines();

			QCOMPARE(sizeToInt(secondPartialLines.size()), expectedLineCount);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision,
			         revisionBeforeReplacement + 2);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.kind,
			         WorldView::NativeRenderCacheDeltaKind::TailAppend);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.fromRevision,
			         revisionBeforeReplacement + 1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.oldLineCount, 3);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.newLineCount, expectedLineCount);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			view.ensureNativeLayoutCaches(secondPartialLines, 400, 400, 0, layoutFont);

			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBeforeReplacement);
			QCOMPARE(view.m_nativeExactLayoutSnapshotCaptures, snapshotCapturesBeforeReplacement);
			QCOMPARE(view.m_nativeExactLayoutSnapshotRestores, snapshotRestoresBeforeReplacement);
			QCOMPARE(view.nativeLayoutForLine(0), firstLayout);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
		}

		void nativeLayoutAdvancesRuntimeRangeRestitchWithoutReset()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 6; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("range-restitch-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 6);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const int                expectedFirstRows  = view.m_nativeLayoutSlots.at(1).visualRows;
			const int                expectedSecondRows = view.m_nativeLayoutSlots.at(2).visualRows;
			const int                expectedLastRows   = view.m_nativeLayoutSlots.at(5).visualRows;
			const QTextLayout *const firstLayout        = view.nativeLayoutForLine(1);
			const QTextLayout *const secondLayout       = view.nativeLayoutForLine(2);
			const QTextLayout *const lastLayout         = view.nativeLayoutForLine(5);
			QVERIFY(firstLayout);
			QVERIFY(secondLayout);
			QVERIFY(lastLayout);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			WorldView::NativeOutputRenderLines restitchedLines;
			restitchedLines.push_back(makeRenderLine(QStringLiteral("range-restitch-old-1"), 2));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("range-restitch-old-2"), 3));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("range-restitch-new"), 99));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("range-restitch-old-5"), 6));
			view.m_nativeRenderModel->m_nativeRenderLineCache = std::move(restitchedLines);
			view.bumpNativeRuntimeRangeRestitchRenderLineCacheRevision(oldLineCount, true, 1, 2, false, 2, 2,
			                                                           1);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 4);
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 4);
			QCOMPARE(view.m_nativeLayoutSlots.at(0).visualRows, expectedFirstRows);
			QCOMPARE(view.m_nativeLayoutSlots.at(1).visualRows, expectedSecondRows);
			QCOMPARE(view.m_nativeLayoutSlots.at(3).visualRows, expectedLastRows);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(0), expectedFirstRows * lineAdvance);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(1), expectedSecondRows * lineAdvance);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(3), expectedLastRows * lineAdvance);
			QCOMPARE(view.nativeLayoutForLine(0), firstLayout);
			QCOMPARE(view.nativeLayoutForLine(1), secondLayout);
			QCOMPARE(view.nativeLayoutForLine(3), lastLayout);
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(2).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(2)));
		}

		void nativeLayoutBulkMiddleReplacementPreservesTopology_data()
		{
			QTest::addColumn<bool>("prepareStateFirst");
			QTest::addColumn<int>("removeCount");
			QTest::addColumn<int>("insertCount");

			QTest::newRow("full-cache-growth") << false << 77 << 221;
			QTest::newRow("full-cache-shrink") << false << 221 << 37;
			QTest::newRow("explicit-state-preparation-growth") << true << 77 << 221;
			QTest::newRow("explicit-state-preparation-shrink") << true << 221 << 37;
		}

		void nativeLayoutBulkMiddleReplacementPreservesTopology()
		{
			QFETCH(bool, prepareStateFirst);
			QFETCH(int, removeCount);
			QFETCH(int, insertCount);

			constexpr int initialLineCount = 640;
			constexpr int replaceFirst     = 173;
			WorldView     view;
			auto          makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int index = 0; index < initialLineCount; ++index)
			{
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("bulk-layout-old-%1").arg(index), index + 1));
			}
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			QVector<qreal> oldHeights;
			oldHeights.reserve(initialLineCount);
			for (int index = 0; index < initialLineCount; ++index)
			{
				const int visualRows                       = index % 5 + 1;
				view.m_nativeLayoutSlots[index].visualRows = visualRows;
				view.m_nativeLayoutSlots[index].rowsExact  = 1;
				const qreal height                         = static_cast<qreal>(visualRows) * lineAdvance;
				view.m_nativeLayoutHeightIndex.setRowCount(index, visualRows);
				oldHeights.push_back(height);
			}
			view.m_nativeLayoutExactPrefixCount = initialLineCount;

			constexpr int            prefixProbeIndex = 61;
			const int                oldSuffixIndex   = replaceFirst + removeCount + 11;
			const int                newSuffixIndex   = replaceFirst + insertCount + 11;
			const QTextLayout *const prefixLayout     = view.nativeLayoutForLine(prefixProbeIndex);
			const QTextLayout *const suffixLayout     = view.nativeLayoutForLine(oldSuffixIndex);
			QVERIFY(prefixLayout);
			QVERIFY(suffixLayout);
			const int expectedSuffixRows = view.m_nativeLayoutSlots.at(oldSuffixIndex).visualRows;

			WorldView::NativeOutputRenderLines replacementLines;
			replacementLines.reserve(initialLineCount - removeCount + insertCount);
			for (int index = 0; index < replaceFirst; ++index)
				replacementLines.push_back(view.m_nativeRenderModel->m_nativeRenderLineCache.at(index));
			for (int index = 0; index < insertCount; ++index)
			{
				replacementLines.push_back(
				    makeRenderLine(QStringLiteral("bulk-layout-new-%1").arg(index), 10000 + index));
			}
			for (int index = replaceFirst + removeCount; index < initialLineCount; ++index)
				replacementLines.push_back(view.m_nativeRenderModel->m_nativeRenderLineCache.at(index));

			qreal expectedTotalHeight = static_cast<qreal>(insertCount) * lineAdvance;
			for (int index = 0; index < replaceFirst; ++index)
				expectedTotalHeight += oldHeights.at(index);
			for (int index = replaceFirst + removeCount; index < initialLineCount; ++index)
				expectedTotalHeight += oldHeights.at(index);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache = std::move(replacementLines);
			view.bumpNativeRuntimeRangeRestitchRenderLineCacheRevision(
			    oldLineCount, false, 0, replaceFirst, false, replaceFirst, removeCount, insertCount);
			const int resetsBefore           = view.m_nativeLayoutCacheResets;
			const int snapshotCapturesBefore = view.m_nativeExactLayoutSnapshotCaptures;
			const int snapshotRestoresBefore = view.m_nativeExactLayoutSnapshotRestores;

			auto      verifyTopology = [&]
			{
				const int expectedLineCount = initialLineCount - removeCount + insertCount;
				QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), expectedLineCount);
				QCOMPARE(sizeToInt(view.m_nativeLayoutHeightIndex.size()), expectedLineCount);
				QCOMPARE(view.nativeLayoutForLine(prefixProbeIndex), prefixLayout);
				QCOMPARE(view.nativeLayoutForLine(newSuffixIndex), suffixLayout);
				QCOMPARE(view.m_nativeLayoutSlots.at(newSuffixIndex).visualRows, expectedSuffixRows);
				QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(newSuffixIndex),
				         oldHeights.at(oldSuffixIndex));
				QVERIFY(qFuzzyCompare(view.m_nativeLayoutHeightIndex.totalHeight() + 1.0,
				                      expectedTotalHeight + 1.0));
				QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
				QCOMPARE(view.m_nativeExactLayoutSnapshotCaptures, snapshotCapturesBefore);
				QCOMPARE(view.m_nativeExactLayoutSnapshotRestores, snapshotRestoresBefore);
			};

			if (prepareStateFirst)
			{
				QVERIFY(view.prepareNativeLayoutRangeState(view.m_nativeRenderModel->m_nativeRenderLineCache,
				                                           400, 400, 0, layoutFont));
				verifyTopology();
			}
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			verifyTopology();
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
		}

		void nativeLayoutRebuildsApproximateMetadataAfterInvalidRuntimeRangeRestitch()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 6; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("range-restitch-invalid-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			view.m_nativeLayoutSlots[0].visualRows = 9;
			view.m_nativeLayoutSlots[0].rowsExact  = 1;
			view.m_nativeLayoutSlots[1].visualRows = 11;
			view.m_nativeLayoutSlots[1].rowsExact  = 1;
			view.m_nativeLayoutHeightIndex.setRowCount(0, 9);
			view.m_nativeLayoutHeightIndex.setRowCount(1, 11);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			WorldView::NativeOutputRenderLines restitchedLines;
			restitchedLines.push_back(makeRenderLine(QStringLiteral("range-restitch-invalid-old-1"), 2));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("range-restitch-invalid-old-2"), 3));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("range-restitch-invalid-new"), 99));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("range-restitch-invalid-old-5"), 6));
			view.m_nativeRenderModel->m_nativeRenderLineCache = std::move(restitchedLines);
			view.bumpNativeRuntimeRangeRestitchRenderLineCacheRevision(oldLineCount, false, 1, 1, false, 1, 1,
			                                                           1);
			QVERIFY(!view.m_nativeLayoutCacheValid);
			view.m_nativeSplitTopHeadTrimPixelsRevision =
			    view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			view.m_nativeSplitTopHeadTrimPixels = 123;
			view.m_nativeSplitTopHeadTrimLines  = 1;

			QVERIFY(view.prepareNativeLayoutRangeState(view.m_nativeRenderModel->m_nativeRenderLineCache, 400,
			                                           400, 0, layoutFont));

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QCOMPARE(sizeToInt(view.m_nativeLayoutHeightIndex.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QVERIFY(view.m_nativeLayoutSlots.at(0).visualRows > 0);
			QVERIFY(view.m_nativeLayoutSlots.at(1).visualRows > 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void nativeLayoutAdvancesRuntimeLineRestitchWithoutReset()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("line-restitch-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 5);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const int                expectedFirstRows  = view.m_nativeLayoutSlots.at(1).visualRows;
			const int                expectedSecondRows = view.m_nativeLayoutSlots.at(3).visualRows;
			const QTextLayout *const firstLayout        = view.nativeLayoutForLine(1);
			const QTextLayout *const secondLayout       = view.nativeLayoutForLine(3);
			QVERIFY(firstLayout);
			QVERIFY(secondLayout);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache[2].text = QStringLiteral("line-restitch-new");
			view.m_nativeRenderModel->m_nativeRenderLineCache[2].firstRuntimeLineNumber = 30;
			view.m_nativeRenderModel->m_nativeRenderLineCache[2].lastRuntimeLineNumber  = 30;
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::RuntimeLineRestitch,
			                                       oldLineCount, false, 0, 2);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 5);
			QCOMPARE(view.m_nativeLayoutSlots.at(1).visualRows, expectedFirstRows);
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(1).rowsExact), 1);
			QCOMPARE(view.m_nativeLayoutSlots.at(3).visualRows, expectedSecondRows);
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(3).rowsExact), 1);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(1), expectedFirstRows * lineAdvance);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(3), expectedSecondRows * lineAdvance);
			QCOMPARE(view.nativeLayoutForLine(1), firstLayout);
			QCOMPARE(view.nativeLayoutForLine(3), secondLayout);
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(2).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(2)));
			QCOMPARE(view.m_nativeLayoutSlots.at(2).visualRows, 1);
		}

		void nativeOutputSelectionBoundsRemapPendingRenderDeltasWithoutLayoutSync()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("selection-snapshot-old-%1").arg(i), true);
			static_cast<void>(view.nativeOutputRenderLines());

			view.selectOutputRange(2, 0, 24);
			QCOMPARE(view.outputSelectionStartLine(), 3);
			QCOMPARE(view.outputSelectionEndLine(), 3);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 2);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("selection-snapshot-tail-5"), 6));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("selection-snapshot-tail-6"), 7));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 2);

			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 2);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			QSignalSpy selectionChangedSpy(&view, &WorldView::outputSelectionChanged);
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionEndLine(), 1);
			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 2);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("selection-snapshot-old-2"));
			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 2);
			QCOMPARE(selectionChangedSpy.size(), 0);

			static_cast<void>(view.synchronizeNativeRuntimeOutputPresentation(false, false));
			QCOMPARE(selectionChangedSpy.size(), 1);
			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 0);
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionEndLine(), 1);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("selection-snapshot-old-2"));
		}

		void nativeOutputSelectionCollapseAfterRemapCommitsNoSelection()
		{
			WorldView view;

			for (int i = 0; i < 5; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("selection-collapse-old-%1").arg(i), true);
			static_cast<void>(view.nativeOutputRenderLines());

			view.selectOutputRange(2, 4, 18);
			QCOMPARE(view.outputSelectionStartLine(), 3);
			QCOMPARE(view.outputSelectionEndLine(), 3);
			QCOMPARE(view.m_hasOutputSelection, true);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache[2].text = QStringLiteral("x");
			view.m_nativeRenderModel->m_nativeRenderLineCache[2].spans.clear();
			view.m_nativeRenderModel->m_nativeRenderLineCache[2].visualHash = 0;
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::RuntimeLineRestitch,
			                                       oldLineCount, false, 0, 2);

			QSignalSpy selectionChangedSpy(&view, &WorldView::outputSelectionChanged);
			static_cast<void>(view.synchronizeNativeRuntimeOutputPresentation(false, false));

			QCOMPARE(selectionChangedSpy.size(), 1);
			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 0);
			QCOMPARE(view.m_nativeOutputSelection.hasSelection, false);
			QCOMPARE(view.m_hasOutputSelection, false);
			QCOMPARE(view.outputSelectionStartLine(), 0);
			QCOMPARE(view.outputSelectionEndLine(), 0);
			QCOMPARE(view.outputSelectionText(), QString());
		}

		void nativeOutputSelectionStartingAtLineEndTracksTimestampPrefixRebuild()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("alpha"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("bravo"), true);

			view.setOutputSelection(1, 2, 6, 4);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("\nbra"));

			setTestWorldAttribute(QStringLiteral("timestamp_output"), QStringLiteral("[stamp] "));
			view.applyRuntimeSettings();

			QCOMPARE(view.outputSelectionText(), QStringLiteral("\n[stamp] bra"));
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionStartColumn(), 14);
			resetTestState();
		}

		void nativeOutputSelectionTracksRawTextAcrossMatchingTimestampPrefix()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target target"), true);
			view.selectOutputRange(0, 7, 13);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));

			setTestWorldAttribute(QStringLiteral("timestamp_output"), QStringLiteral("target "));
			view.applyRuntimeSettings();

			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 15);
			resetTestState();
		}

		void nativeOutputSelectionSkipsSourceResolutionForUnrelatedTailAppend()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("selected text"), true);
			view.selectOutputRange(0, 0, 8);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("unrelated tail"), true);
			static_cast<void>(view.nativeOutputRenderLines());

			QVERIFY(!view.m_nativeOutputSelection.anchorSourceResolutionPending);
			QVERIFY(!view.m_nativeOutputSelection.cursorSourceResolutionPending);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("selected"));
			resetTestState();
		}

		void nativeOutputSelectionStartingAtCompositeEndTracksSourceAcrossSplit()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->addLine(QStringLiteral("alpha"), WorldRuntime::LineOutput, false);
			runtime->addLine(QStringLiteral("beta"), WorldRuntime::LineOutput, true);
			runtime->addLine(QStringLiteral("gamma"), WorldRuntime::LineOutput, true);

			view.setOutputSelection(1, 2, 10, 3);
			const QString selectedText = view.outputSelectionText();
			QCOMPARE(selectedText, QStringLiteral("\nga"));

			QVector<WorldRuntime::LineEntry> splitLines;
			splitLines.reserve(runtime->lines().size());
			for (const WorldRuntime::LineEntry &line : runtime->lines())
				splitLines.push_back(line);
			splitLines[0].hardReturn = true;
			runtime->replaceOutputLines(splitLines);

			QCOMPARE(view.m_nativeOutputSelection.renderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QVERIFY(!view.m_nativeOutputSelection.anchorSourceResolutionPending);
			QVERIFY(!view.m_nativeOutputSelection.cursorSourceResolutionPending);
			QCOMPARE(view.outputSelectionText(), selectedText);
			QCOMPARE(view.outputSelectionStartLine(), 2);
			QCOMPARE(view.outputSelectionStartColumn(), 5);
			resetTestState();
		}

		void nativeOutputSelectionClearsImmediatelyWhenPresentationRestoreRemovesItsSource()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->addLine(QStringLiteral("selected source"), WorldRuntime::LineOutput, true);
			view.selectOutputRange(0, 0, 8);
			QVERIFY(view.m_nativeOutputSelection.hasSelection);
			QVERIFY(view.m_hasOutputSelection);

			QSignalSpy              selectionChangedSpy(&view, &WorldView::outputSelectionChanged);
			WorldRuntime::LineEntry replacement =
			    makeRuntimeLine(QStringLiteral("replacement"), WorldRuntime::LineOutput, true, 100);
			runtime->replaceOutputLines({replacement});

			QCOMPARE(selectionChangedSpy.size(), 1);
			QVERIFY(!view.m_nativeOutputSelection.hasSelection);
			QVERIFY(!view.m_hasOutputSelection);
			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 0);
			QCOMPARE(view.m_nativeOutputSelection.renderRevision, quint64{0});
			resetTestState();
		}

		void nativeOutputSelectionTracksForcedPartialCommit()
		{
			resetTestState();

			WorldRuntime *const   runtime = runtimeForTest();
			WorldView             view;
			WorldCommandProcessor processor;
			setTestRuntimeObserver(view, runtime);
			processor.setView(&view);
			processor.setRuntime(runtime);
			runtime->setCommandProcessor(&processor);
			auto resetProcessor = qScopeGuard(
			    [runtime, &processor]
			    {
				    runtime->setCommandProcessor(nullptr);
				    processor.setRuntime(nullptr);
			    });
			QObject::connect(runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLinePartialReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLinePartialReceived);

			QSignalSpy partialUpdatedSpy(runtime, &WorldRuntime::partialOutputPresentationUpdated);
			runtime->receiveRawData(QByteArrayLiteral("target partial"));
			QTRY_COMPARE(view.outputLines().constLast(), QStringLiteral("target partial"));
			QTRY_COMPARE(partialUpdatedSpy.count(), 1);
			QCOMPARE(partialUpdatedSpy.constFirst().constFirst().toString(),
			         QStringLiteral("target partial"));
			view.setOutputSelection(1, 1, 1, 7);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.m_nativeOutputSelection.anchorSource.kind,
			         WorldView::NativeOutputSourceFragmentKind::PartialOutput);

			QVERIFY(view.commitPendingIncomingPartialOutput());
			QCOMPARE(view.m_nativeOutputSelection.anchorSource.kind,
			         WorldView::NativeOutputSourceFragmentKind::RuntimeLine);
			QCoreApplication::processEvents();

			QVERIFY(view.m_nativeOutputSelection.hasSelection);
			QVERIFY(view.m_nativeOutputSelection.anchorSource.valid);
			QCOMPARE(view.m_nativeOutputSelection.anchorSource.kind,
			         WorldView::NativeOutputSourceFragmentKind::RuntimeLine);
			QCOMPARE(view.m_nativeOutputSelection.anchorSource.lineNumber,
			         runtime->lines().constLast().lineNumber);
			const WorldView::NativeOutputRenderLines &renderLines = view.nativeOutputRenderLines();
			QCOMPARE(renderLines.size(), qsizetype{1});
			QCOMPARE(renderLines.constFirst().firstRuntimeLineNumber,
			         runtime->lines().constLast().lineNumber);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionStartColumn(), 1);
			runtime->setCommandProcessor(nullptr);
			processor.setRuntime(nullptr);
			resetProcessor.dismiss();
			resetTestState();
		}

		void nativeOutputSelectionBindsBeforeIncomingLineCallbackSnapshot()
		{
			resetTestState();

			WorldRuntime *const   runtime = runtimeForTest();
			WorldView             view;
			WorldCommandProcessor processor;
			setTestRuntime(view, runtime);
			processor.setView(&view);
			processor.setRuntime(runtime);
			runtime->setCommandProcessor(&processor);
			const auto resetProcessor = qScopeGuard(
			    [runtime, &processor]
			    {
				    runtime->setCommandProcessor(nullptr);
				    processor.setRuntime(nullptr);
			    });
			QObject::connect(runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLinePartialReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLinePartialReceived);

			runtime->receiveRawData(QByteArrayLiteral("target partial"));
			QTRY_COMPARE(view.outputLines().constLast(), QStringLiteral("target partial"));
			view.setOutputSelection(1, 1, 1, 7);
			QCOMPARE(view.m_nativeOutputSelection.anchorSource.kind,
			         WorldView::NativeOutputSourceFragmentKind::PartialOutput);

			QSharedPointer<const LuaCallbackSnapshot> reservationSnapshot;
			QObject::connect(
			    runtime, &WorldRuntime::partialOutputPresentationReserved, &view,
			    [runtime, &reservationSnapshot]
			    { reservationSnapshot = runtime->luaCallbackSnapshotForBridgedCall(); },
			    Qt::DirectConnection);
			runtime->receiveRawData(QByteArrayLiteral("\n"));

			QTRY_VERIFY(reservationSnapshot);
			QVERIFY(reservationSnapshot->commandUiPresentation);
			QCOMPARE(reservationSnapshot->commandUiPresentation->state.outputSelectionStartLine, 1);
			QCOMPARE(reservationSnapshot->commandUiPresentation->state.outputSelectionEndLine, 1);
			QCOMPARE(reservationSnapshot->commandUiPresentation->state.outputSelectionStartColumn, 1);
			QCOMPARE(reservationSnapshot->commandUiPresentation->state.outputSelectionEndColumn, 7);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.m_nativeOutputSelection.anchorSource.kind,
			         WorldView::NativeOutputSourceFragmentKind::RuntimeLine);
			Q_UNUSED(resetProcessor);
			resetTestState();
		}

		void staleIncomingPartialRevisionCannotReplaceCompletedPresentation()
		{
			resetTestState();

			WorldRuntime *const   runtime = runtimeForTest();
			WorldView             view;
			WorldCommandProcessor processor;
			setTestRuntimeObserver(view, runtime);
			processor.setView(&view);
			processor.setRuntime(runtime);
			runtime->setCommandProcessor(&processor);
			const auto resetProcessor = qScopeGuard(
			    [runtime, &processor]
			    {
				    runtime->setCommandProcessor(nullptr);
				    processor.setRuntime(nullptr);
			    });
			QObject::connect(runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLinePartialReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLinePartialReceived);

			QSignalSpy incomingPartialSpy(runtime, &WorldRuntime::incomingStyledLinePartialReceived);
			runtime->receiveRawData(QByteArrayLiteral("visible-partial"));
			QTRY_COMPARE(view.outputLines(), QStringList{QStringLiteral("visible-partial")});
			QCOMPARE(incomingPartialSpy.size(), 1);
			const quint64 staleRevision = incomingPartialSpy.constFirst().at(2).toULongLong();

			runtime->receiveRawData(QByteArrayLiteral("\n"));
			QTRY_COMPARE(view.outputLines(), QStringList{QStringLiteral("visible-partial")});
			QSignalSpy presentationSpy(runtime, &WorldRuntime::partialOutputPresentationUpdated);
			processor.onIncomingStyledLinePartialReceived(QStringLiteral("stale-partial"), {}, staleRevision);
			QCoreApplication::processEvents();

			QCOMPARE(presentationSpy.size(), 0);
			QCOMPARE(view.outputLines(), QStringList{QStringLiteral("visible-partial")});
			Q_UNUSED(resetProcessor);
			resetTestState();
		}

		void pinnedRuntimeCachePreservesFindAndSelectionSourceThroughPartialReplacement()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->addLine(QStringLiteral("base "), WorldRuntime::LineOutput, false);
			static_cast<void>(view.nativeOutputRenderLines());
			view.applyRuntimeSettingsWithoutOutputRebuild();
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheSource,
			         WorldView::NativeRenderCacheSource::RuntimePinned);

			view.updatePartialOutputText(QStringLiteral("target target"));
			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			const int secondMatchColumn = view.outputSelectionStartColumn();
			view.updatePartialOutputText(QStringLiteral("prefix target target"));

			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QVERIFY(view.outputSelectionStartColumn() > secondMatchColumn);
			const int shiftedSecondMatchColumn = view.outputSelectionStartColumn();
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QVERIFY(view.outputSelectionStartColumn() < shiftedSecondMatchColumn);
			resetTestState();
		}

		void outputBatchSelectionUsesPinnedSourceFragmentsUntilCompletion()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->addLine(QStringLiteral("alpha target omega"), WorldRuntime::LineOutput, true);
			static_cast<void>(view.nativeOutputRenderLines());

			runtime->beginOutputViewMutationBatch();
			QVector<WorldRuntime::LineEntry> replacementLines;
			replacementLines.reserve(runtime->lines().size());
			for (const WorldRuntime::LineEntry &entry : runtime->lines())
				replacementLines.push_back(entry);
			replacementLines.first().text.prepend(QStringLiteral("prefix "));
			runtime->replaceOutputLines(replacementLines);

			QCOMPARE(view.outputLines(), QStringList{QStringLiteral("alpha target omega")});
			view.selectOutputRange(0, 6, 12);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.m_nativeOutputSelection.anchorSource.fragmentSnapshot,
			         QStringLiteral("alpha target omega"));
			runtime->endOutputViewMutationBatch();

			QCOMPARE(view.outputLines(), QStringList{QStringLiteral("prefix alpha target omega")});
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 14);
			resetTestState();
		}

		void runtimeSettingsPinConsumesPendingRuntimeAppend()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->addLine(QStringLiteral("existing line"), WorldRuntime::LineOutput, true);
			static_cast<void>(view.nativeOutputRenderLines());

			runtime->addLine(QStringLiteral("pending line"), WorldRuntime::LineOutput, true);
			QVERIFY(view.m_nativeRenderModel->m_nativeRuntimeAppendPending);
			view.applyRuntimeSettingsWithoutOutputRebuild();

			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheSource,
			         WorldView::NativeRenderCacheSource::RuntimePinned);
			QCOMPARE(view.outputLines(),
			         QStringList({QStringLiteral("existing line"), QStringLiteral("pending line")}));
			resetTestState();
		}

		void runtimeSettingsPinConsumesPendingRuntimeRestitch()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->beginIncomingLineLuaContext(QStringLiteral("before restitch"), WorldRuntime::LineOutput,
			                                     {});
			QVERIFY(runtime->reserveIncomingLineLuaContextInBuffer());
			static_cast<void>(view.nativeOutputRenderLines());

			QVERIFY(runtime->updateBufferedIncomingLineLuaContext(QStringLiteral("after restitch"),
			                                                      WorldRuntime::LineOutput, {}));
			QVERIFY(view.m_nativeRenderModel->m_nativeRuntimeLineRestitchIndex >= 0 ||
			        view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex >= 0);
			view.applyRuntimeSettingsWithoutOutputRebuild();

			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheSource,
			         WorldView::NativeRenderCacheSource::RuntimePinned);
			QCOMPARE(view.outputLines(), QStringList({QStringLiteral("after restitch")}));
			runtime->endIncomingLineLuaContext();
			resetTestState();
		}

		void runtimeSettingsPinPreservesActiveSplitView()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtime);
			for (int i = 0; i < 240; ++i)
				runtime->addLine(QStringLiteral("split pin line %1").arg(i), WorldRuntime::LineOutput, true);
			QCoreApplication::processEvents();
			view.setScrollbackSplitActive(true);

			const auto [topPane, livePane] = findSplitOutputBrowsers(view);
			QVERIFY(topPane);
			QVERIFY(livePane);
			QScrollBar *const topBar  = topPane->verticalScrollBar();
			QScrollBar *const liveBar = livePane->verticalScrollBar();
			QVERIFY(topBar);
			QVERIFY(liveBar);
			topBar->setValue(topBar->maximum() / 2);
			const int topPosition = topBar->value();

			runtime->addLine(QStringLiteral("pending split line"), WorldRuntime::LineOutput, true);
			QVERIFY(view.m_nativeRenderModel->m_nativeRuntimeAppendPending);
			view.applyRuntimeSettingsWithoutOutputRebuild();
			QCoreApplication::processEvents();

			QVERIFY(view.isScrollbackSplitActive());
			QCOMPARE(topBar->value(), topPosition);
			QCOMPARE(liveBar->value(), liveBar->maximum());
			QCOMPARE(view.outputLines().constLast(), QStringLiteral("pending split line"));
			resetTestState();
		}

		void runtimeObserverRestoreCannotDivergeFromRuntimeBuffer()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			runtime->addLine(QStringLiteral("runtime line"), WorldRuntime::LineOutput, true);
			WorldView view;
			setTestRuntimeObserver(view, runtime);

			const QVector<WorldRuntime::LineEntry> unrelatedLines{
			    makeRuntimeLine(QStringLiteral("unrelated line"), WorldRuntime::LineOutput, true, 100),
			};
			view.restoreOutputFromPersistedLines(unrelatedLines);

			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheSource,
			         WorldView::NativeRenderCacheSource::RuntimeLive);
			QVERIFY(view.m_nativeStandaloneOutputLines.isEmpty());
			QCOMPARE(view.outputLines(), QStringList({QStringLiteral("runtime line")}));

			runtime->addLine(QStringLiteral("runtime tail"), WorldRuntime::LineOutput, true);
			QCOMPARE(view.outputLines(),
			         QStringList({QStringLiteral("runtime line"), QStringLiteral("runtime tail")}));
			resetTestState();
		}

		void commandUiSnapshotSelectionBoundsRemapPendingRenderDeltasWithoutLayoutSync()
		{
			WorldView view;
			runtimeForTest()->setView(&view);
			auto makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("runtime-selection-snapshot-old-%1").arg(i), true);
			static_cast<void>(view.nativeOutputRenderLines());

			view.selectOutputRange(2, 0, 32);
			const WorldRuntime::CommandUiSnapshot initialSnapshot =
			    runtimeForTest()->commandUiSnapshot(false, false, false);
			QVERIFY(initialSnapshot.hasView);
			QCOMPARE(initialSnapshot.outputSelectionStartLine, 3);
			QCOMPARE(initialSnapshot.outputSelectionEndLine, 3);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 2);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("runtime-selection-snapshot-tail-5"), 6));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("runtime-selection-snapshot-tail-6"), 7));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 2);

			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 2);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			const WorldRuntime::CommandUiSnapshot pendingSnapshot =
			    runtimeForTest()->commandUiSnapshot(false, false, false);
			QVERIFY(pendingSnapshot.hasView);
			QCOMPARE(pendingSnapshot.outputSelectionStartLine, 1);
			QCOMPARE(pendingSnapshot.outputSelectionEndLine, 1);
			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 2);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("runtime-selection-snapshot-old-2"));
			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 2);

			static_cast<void>(view.synchronizeNativeRuntimeOutputPresentation(false, false));
			const WorldRuntime::CommandUiSnapshot remappedSnapshot =
			    runtimeForTest()->commandUiSnapshot(false, false, false);
			QCOMPARE(view.m_nativeSelectionPendingHeadTrimLines, 0);
			QCOMPARE(remappedSnapshot.outputSelectionStartLine, 1);
			QCOMPARE(remappedSnapshot.outputSelectionEndLine, 1);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("runtime-selection-snapshot-old-2"));
			runtimeForTest()->setView(nullptr);
		}

		void nativeOutputHitTestUsesRangeLayoutWithoutFullCacheSync()
		{
			resetTestState();

			WorldView view;
			view.resize(720, 420);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QCoreApplication::processEvents();

			for (int i = 0; i < 96; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("hit-test-range-layout-%1").arg(i, 3, 10, QLatin1Char('0')), true);

			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QVERIFY(!initialLines.isEmpty());
			auto *const browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->viewport());

			QRect viewportRect = browser->viewport()->rect();
			QVERIFY(!viewportRect.isEmpty());
			constexpr bool wrapEnabled     = true;
			int            wrapWidthPixels = view.nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
			int localWrapWidthPixels = view.nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
			const int   lineSpacing  = qMax(0, view.m_lineSpacing);
			const QFont layoutFont   = browser->font();

			view.ensureNativeLayoutCaches(initialLines, wrapWidthPixels, localWrapWidthPixels, lineSpacing,
			                              layoutFont);
			static_cast<void>(view.ensureNativeLayoutRange(initialLines, 0, 8, wrapWidthPixels,
			                                               localWrapWidthPixels, lineSpacing, layoutFont));
			QVERIFY(view.m_nativeLayoutSlots.at(0).rowsExact != 0);
			QVERIFY(view.nativeLayoutCacheReadyFor(initialLines, wrapWidthPixels, localWrapWidthPixels,
			                                       lineSpacing, layoutFont));
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), sizeToInt(initialLines.size()));

			const int                         resetsBefore         = view.m_nativeLayoutCacheResets;
			const int                         measurementsBefore   = view.m_nativeLayoutRowMeasurements;
			const quint64                     cachedRevisionBefore = view.m_nativeLayoutCachedRenderRevision;
			WorldView::NativeOutputRenderLine tailLine;
			tailLine.text                   = QStringLiteral("hit-test-range-layout-tail");
			tailLine.fadeTimestamp          = {};
			tailLine.firstRuntimeLineNumber = 97;
			tailLine.lastRuntimeLineNumber  = 97;
			tailLine.flags                  = WorldRuntime::LineOutput;
			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 2);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(tailLine));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 2);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.fromRevision, cachedRevisionBefore);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.oldLineCount, oldLineCount);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.newLineCount, oldLineCount - 1);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), oldLineCount - 1);

			WorldView::NativeOutputPosition position;
			const QPoint                    hitPoint = viewportRect.center();
			QVERIFY(view.nativeOutputHitTest(reinterpret_cast<WrapTextBrowser *>(browser), hitPoint, position,
			                                 nullptr, nullptr, true));

			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
			QVERIFY(view.m_nativeLayoutCachedRenderRevision > cachedRevisionBefore);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QVERIFY(view.m_nativeLayoutRowMeasurements <= measurementsBefore + 6);
			QVERIFY(position.line >= 0);
			QVERIFY(position.line < view.m_nativeRenderModel->m_nativeRenderLineCache.size());

			wrapWidthPixels               = view.m_nativeLayoutCachedWrapWidth;
			localWrapWidthPixels          = view.m_nativeLayoutCachedLocalWrapWidth;
			const QFont rangePreparedFont = view.m_nativeLayoutCachedFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, wrapWidthPixels,
			                              localWrapWidthPixels, lineSpacing, rangePreparedFont);
			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void nativeOutputCharacterRectUsesRangeLayoutWithoutFullCacheSync()
		{
			resetTestState();

			WorldView view;
			view.resize(720, 420);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QCoreApplication::processEvents();

			for (int i = 0; i < 24; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("character-rect-range-layout-%1").arg(i, 2, 10, QLatin1Char('0')), true);

			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QVERIFY(!initialLines.isEmpty());
			auto *const browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->viewport());

			const QRect viewportRect = browser->viewport()->rect();
			QVERIFY(!viewportRect.isEmpty());
			constexpr bool wrapEnabled     = true;
			const int      wrapWidthPixels = view.nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
			const int      localWrapWidthPixels =
			    view.nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
			const int   lineSpacing = qMax(0, view.m_lineSpacing);
			const QFont layoutFont  = browser->font();
			view.ensureNativeLayoutCaches(initialLines, wrapWidthPixels, localWrapWidthPixels, lineSpacing,
			                              layoutFont);
			QVERIFY(view.nativeLayoutCacheReadyFor(initialLines, wrapWidthPixels, localWrapWidthPixels,
			                                       lineSpacing, layoutFont));

			WorldView::NativeOutputRenderLine tailLine;
			tailLine.text                   = QStringLiteral("character-rect-range-layout-tail");
			tailLine.fadeTimestamp          = {};
			tailLine.firstRuntimeLineNumber = 25;
			tailLine.lastRuntimeLineNumber  = 25;
			tailLine.flags                  = WorldRuntime::LineOutput;
			const int     oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			const int     resetsBefore = view.m_nativeLayoutCacheResets;
			const quint64 cachedRevisionBefore = view.m_nativeLayoutCachedRenderRevision;
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(tailLine));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::TailAppend,
			                                       oldLineCount, false);

			QRect globalRect;
			QVERIFY(view.nativeOutputCharacterRect(reinterpret_cast<WrapTextBrowser *>(browser), {0, 0},
			                                       globalRect));
			QVERIFY(!globalRect.isEmpty());
			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
			QVERIFY(view.m_nativeLayoutCachedRenderRevision > cachedRevisionBefore);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			resetTestState();
		}

		void nativeLayoutAdvancesAcrossConsecutiveExactDeltasWithoutReset()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 6; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("range-prepared-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 6);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const int                expectedFirstRows  = view.m_nativeLayoutSlots.at(2).visualRows;
			const int                expectedSecondRows = view.m_nativeLayoutSlots.at(3).visualRows;
			const QTextLayout *const firstLayout        = view.nativeLayoutForLine(2);
			const QTextLayout *const secondLayout       = view.nativeLayoutForLine(3);
			QVERIFY(firstLayout);
			QVERIFY(secondLayout);
			const int expectedHeadTrimPixels =
			    qMax(1, static_cast<int>(std::round(view.nativeLayoutCumulativeHeightAt(2))));

			const quint64 exactRevisionBeforeRangePrep    = view.m_nativeLayoutCachedRenderRevision;
			const int     resetsBefore                    = view.m_nativeLayoutCacheResets;
			const int     snapshotCapturesBeforeRangePrep = view.m_nativeExactLayoutSnapshotCaptures;
			const int     snapshotRestoresBeforeRangePrep = view.m_nativeExactLayoutSnapshotRestores;
			int           oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 2);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("range-prepared-tail-6"), 7));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 2);

			QVERIFY(view.prepareNativeLayoutRangeState(view.m_nativeRenderModel->m_nativeRenderLineCache, 400,
			                                           400, 0, layoutFont));
			QVERIFY(view.m_nativeLayoutCachedRenderRevision > exactRevisionBeforeRangePrep);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 5);
			QCOMPARE(view.m_nativeLayoutSlots.at(0).visualRows, expectedFirstRows);
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(0).rowsExact), 1);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(0), expectedFirstRows * lineAdvance);
			QCOMPARE(view.nativeLayoutForLine(0), firstLayout);
			QCOMPARE(view.m_nativeExactLayoutSnapshotCaptures, snapshotCapturesBeforeRangePrep);
			QCOMPARE(view.m_nativeExactLayoutSnapshotRestores, snapshotRestoresBeforeRangePrep);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, expectedHeadTrimPixels);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 2);
			QVERIFY(view.m_nativeLayoutSlots.at(4).visualRows > 0);
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(4).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(4)));

			const quint64 eagerlyPreparedRevision = view.m_nativeLayoutCachedRenderRevision;
			oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("range-prepared-tail-7"), 8));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::TailAppend,
			                                       oldLineCount);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QVERIFY(view.m_nativeLayoutCachedRenderRevision > eagerlyPreparedRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, expectedHeadTrimPixels);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 2);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.headTrimCount, 0);

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
			QCOMPARE(view.m_nativeExactLayoutSnapshotCaptures, snapshotCapturesBeforeRangePrep);
			QCOMPARE(view.m_nativeExactLayoutSnapshotRestores, snapshotRestoresBeforeRangePrep);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 6);
			QCOMPARE(view.m_nativeLayoutSlots.at(0).visualRows, expectedFirstRows);
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(0).rowsExact), 1);
			QCOMPARE(view.m_nativeLayoutSlots.at(1).visualRows, expectedSecondRows);
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(1).rowsExact), 1);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(0), expectedFirstRows * lineAdvance);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(1), expectedSecondRows * lineAdvance);
			QCOMPARE(view.nativeLayoutForLine(0), firstLayout);
			QCOMPARE(view.nativeLayoutForLine(1), secondLayout);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, expectedHeadTrimPixels);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 2);
		}

		void nativeSplitTopHeadTrimPixelsDoNotCarryAcrossFullReset()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-reset-old-0"), 1));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-reset-old-1"), 2));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              QFont{});
			int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-reset-old-2"), 3));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::TailAppend,
			                                       oldLineCount);
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              QFont{});

			QVERIFY(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision > 0);
			QVERIFY(view.m_nativeLayoutCachedRenderRevision > 0);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimAdjustedRevision, quint64{0});
			view.m_nativeSplitTopHeadTrimPixelsRevision =
			    view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			view.m_nativeSplitTopHeadTrimPixels = 42;
			view.m_nativeSplitTopHeadTrimLines  = 2;

			oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.clear();
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-reset-new-0"), 100));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::FullReset,
			                                       oldLineCount);

			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void nativeFullResetClearsSplitTrimStateAndDefersLayoutRefresh()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("full-reset-replay-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			view.m_nativeLayoutSlots[2].visualRows = 12;
			view.m_nativeLayoutSlots[2].rowsExact  = 1;
			view.m_nativeLayoutHeightIndex.setRowCount(2, 12);

			int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 2);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-reset-replay-tail-5"), 6));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 2);

			oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.clear();
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-reset-replay-new"), 100));
			const quint64 metadataRefreshesBeforeFullReset = view.m_nativeLayoutMetadataRefreshes;
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::FullReset,
			                                       oldLineCount);

			QVERIFY(!view.m_nativeLayoutCacheValid);
			QCOMPARE(view.m_nativeLayoutMetadataRefreshes, metadataRefreshesBeforeFullReset);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QVERIFY(view.m_nativeLayoutCacheValid);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 1);
			QCOMPARE(view.m_nativeLayoutMetadataRefreshes, metadataRefreshesBeforeFullReset + 1);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void nativeSplitTopHeadTrimPixelsClearWhenEagerRangeTopologyFails()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("range-replay-fail-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			view.m_nativeLayoutSlots[0].visualRows = 7;
			view.m_nativeLayoutSlots[0].rowsExact  = 1;
			view.m_nativeLayoutHeightIndex.setRowCount(0, 7);
			view.m_nativeLayoutSlots.removeLast();

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("range-replay-fail-tail"), 6));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 1);
			QVERIFY(!view.m_nativeLayoutCacheValid);
			view.m_nativeSplitTopHeadTrimPixelsRevision =
			    view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			view.m_nativeSplitTopHeadTrimPixels = 123;
			view.m_nativeSplitTopHeadTrimLines  = 1;

			QVERIFY(view.prepareNativeLayoutRangeState(view.m_nativeRenderModel->m_nativeRenderLineCache, 400,
			                                           400, 0, layoutFont));

			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QCOMPARE(sizeToInt(view.m_nativeLayoutHeightIndex.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void nativeSplitTopHeadTrimPixelsClearWhenEagerFullTopologyFails()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("full-replay-fail-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			view.m_nativeLayoutSlots[0].visualRows = 7;
			view.m_nativeLayoutSlots[0].rowsExact  = 1;
			view.m_nativeLayoutHeightIndex.setRowCount(0, 7);
			view.m_nativeLayoutHeightIndex.resize(4);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-replay-fail-tail"), 6));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 1);
			QVERIFY(!view.m_nativeLayoutCacheValid);
			view.m_nativeSplitTopHeadTrimPixelsRevision =
			    view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			view.m_nativeSplitTopHeadTrimPixels = 123;
			view.m_nativeSplitTopHeadTrimLines  = 1;

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QCOMPARE(sizeToInt(view.m_nativeLayoutHeightIndex.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void nativeLayoutTopologyFailureRebuildsSafely()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("fallback-exact-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const int resetsBeforeFailure           = view.m_nativeLayoutCacheResets;
			const int snapshotCapturesBeforeFailure = view.m_nativeExactLayoutSnapshotCaptures;
			const int snapshotRestoresBeforeFailure = view.m_nativeExactLayoutSnapshotRestores;
			view.m_nativeLayoutSlots.removeLast();

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("fallback-exact-tail"), 6));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 1);
			QVERIFY(!view.m_nativeLayoutCacheValid);

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBeforeFailure + 1);
			QCOMPARE(view.m_nativeExactLayoutSnapshotCaptures, snapshotCapturesBeforeFailure);
			QCOMPARE(view.m_nativeExactLayoutSnapshotRestores, snapshotRestoresBeforeFailure);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QCOMPARE(sizeToInt(view.m_nativeLayoutHeightIndex.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			for (int index = 0; index < view.m_nativeRenderModel->m_nativeRenderLineCache.size(); ++index)
			{
				QCOMPARE(view.m_nativeLayoutSlots.at(index).runtimeLineKey,
				         WorldView::nativeRuntimeLineKey(
				             view.m_nativeRenderModel->m_nativeRenderLineCache.at(index)));
			}
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
		}

		void nativeSplitTopHeadTrimPixelsDoNotCommitAcrossRangeKeyMismatch()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("range-key-mismatch-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			view.m_nativeLayoutSlots[0].visualRows = 9;
			view.m_nativeLayoutSlots[0].rowsExact  = 1;
			view.m_nativeLayoutHeightIndex.setRowCount(0, 9);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("range-key-mismatch-tail"), 6));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 1);

			QVERIFY(view.prepareNativeLayoutRangeState(view.m_nativeRenderModel->m_nativeRenderLineCache, 420,
			                                           420, 0, layoutFont));

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QVERIFY(view.m_nativeLayoutSlots.at(0).visualRows > 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void nativeSplitTopHeadTrimPixelsDoNotCommitAcrossFullCacheKeyMismatch()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 5; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("full-key-mismatch-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			view.m_nativeLayoutSlots[0].visualRows = 9;
			view.m_nativeLayoutSlots[0].rowsExact  = 1;
			view.m_nativeLayoutHeightIndex.setRowCount(0, 9);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-key-mismatch-tail"), 6));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 1);

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 420, 420, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void nativeSplitTopHeadTrimPixelsDoNotCommitAcrossFullCacheLocalWrapMismatch()
		{
			WorldView view;
			auto      makeRenderLine =
			    [](const QString &text, const qint64 lineNumber, const int flags = WorldRuntime::LineOutput)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = flags;
				return line;
			};

			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(makeRenderLine(
			    QStringLiteral("full-local-wrap-mismatch-old-local-line-with-enough-text-to-wrap"), 1,
			    WorldRuntime::LineNote));
			for (int i = 1; i < 5; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("full-local-wrap-mismatch-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 140, 0,
			                              layoutFont);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			view.m_nativeLayoutSlots[0].visualRows = 4;
			view.m_nativeLayoutSlots[0].rowsExact  = 1;
			view.m_nativeLayoutHeightIndex.setRowCount(0, 4);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("full-local-wrap-mismatch-tail"), 6));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 1);

			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 220, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeLayoutCachedLocalWrapWidth, 220);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()),
			         sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size()));
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision, quint64{0});
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, 0);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 0);
		}

		void hoverRefreshResolvesNativeOutputStateDeterministically()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QCoreApplication::processEvents();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("cached passive hover"), true);
			static_cast<void>(view.nativeOutputRenderLines());
			QTextBrowser *const browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->viewport());
			QCursor::setPos(browser->viewport()->mapToGlobal(browser->viewport()->rect().center()));

			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = false;
			const quint64 renderRevisionBefore = view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;

			view.applyHoveredHyperlink(QStringLiteral("https://example.invalid/cached"));
			QVERIFY(view.hyperlinkHoverActive());
			QCOMPARE(view.currentHoveredHyperlink(), QStringLiteral("https://example.invalid/cached"));
			view.refreshHoveredHyperlinkFromCursor();
			QVERIFY(!view.hyperlinkHoverActive());
			QCOMPARE(view.currentHoveredHyperlink(), QString());
			QVERIFY(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision > renderRevisionBefore);
			QVERIFY(view.m_nativeRenderModel->m_nativeRenderLineCacheValid);

			resetTestState();
		}

		void nativeMouseMoveResolvesWordUnderMenuWithRangeLayout()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(640, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QCoreApplication::processEvents();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("hoverword marker"), true);
			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QVERIFY(!initialLines.isEmpty());

			QTextBrowser *const browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->viewport());

			const QRect viewportRect = browser->viewport()->rect();
			QVERIFY(!viewportRect.isEmpty());
			constexpr bool wrapEnabled     = true;
			const int      wrapWidthPixels = view.nativeWrapWidthPixels(viewportRect.width(), wrapEnabled);
			const int      localWrapWidthPixels =
			    view.nativeLocalWrapWidthPixels(viewportRect.width(), wrapEnabled);
			const int   lineSpacing = qMax(0, view.m_lineSpacing);
			const QFont layoutFont  = browser->font();
			view.ensureNativeLayoutCaches(initialLines, wrapWidthPixels, localWrapWidthPixels, lineSpacing,
			                              layoutFont);

			QPoint hoverPoint{-1, -1};
			for (int y = viewportRect.top(); y <= viewportRect.bottom() && hoverPoint.x() < 0; y += 2)
			{
				for (int x = viewportRect.left(); x <= viewportRect.right(); x += 2)
				{
					WorldView::NativeOutputPosition position;
					bool                            textHit = false;
					if (!view.nativeOutputHitTest(reinterpret_cast<WrapTextBrowser *>(browser), {x, y},
					                              position, nullptr, nullptr, true, true, &textHit) ||
					    !textHit)
					{
						continue;
					}
					if (view.wordAtNativeOutputPosition(position) == QStringLiteral("hoverword"))
					{
						hoverPoint = {x, y};
						break;
					}
				}
			}
			QVERIFY2(hoverPoint.x() >= 0 && hoverPoint.y() >= 0, "Expected point over hoverword.");

			WorldView::NativeOutputRenderLine tailLine;
			tailLine.text                   = QStringLiteral("mouse-move-range-tail");
			tailLine.fadeTimestamp          = {};
			tailLine.firstRuntimeLineNumber = 2;
			tailLine.lastRuntimeLineNumber  = 2;
			tailLine.flags                  = WorldRuntime::LineOutput;
			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(std::move(tailLine));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::TailAppend,
			                                       oldLineCount, false);
			const int resetsBefore = view.m_nativeLayoutCacheResets;
			g_wordUnderMenu.clear();
			g_wordUnderMenuResolved = false;

			const QPoint globalHoverPoint = browser->viewport()->mapToGlobal(hoverPoint);
			QMouseEvent  moveEvent(QEvent::MouseMove, QPointF(hoverPoint), QPointF(hoverPoint),
			                       QPointF(globalHoverPoint), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
			view.eventFilter(browser->viewport(), &moveEvent);
			QCoreApplication::processEvents();

			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
			QVERIFY(runtimeForTest()->wordUnderMenuResolved());
			QCOMPARE(runtimeForTest()->wordUnderMenu(), QStringLiteral("hoverword"));
			runtimeForTest()->setView(nullptr);
			resetTestState();
		}

		void nativeLayoutAdvancesMixedDeltasWithoutReset()
		{
			WorldView view;
			auto      makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			for (int i = 0; i < 6; ++i)
				view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
				    makeRenderLine(QStringLiteral("mixed-delta-old-%1").arg(i), i + 1));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 6);
			const qreal lineAdvance = view.m_nativeLayoutCachedRowAdvance.pixels();
			QVERIFY(lineAdvance > 0.0);
			makeNativeLayoutCacheExact(view, view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                           layoutFont);
			const int                expectedFirstRows  = view.m_nativeLayoutSlots.at(2).visualRows;
			const int                expectedSecondRows = view.m_nativeLayoutSlots.at(3).visualRows;
			const QTextLayout *const firstLayout        = view.nativeLayoutForLine(2);
			const QTextLayout *const secondLayout       = view.nativeLayoutForLine(3);
			QVERIFY(firstLayout);
			QVERIFY(secondLayout);
			const int expectedHeadTrimPixels =
			    qMax(1, static_cast<int>(std::round(view.nativeLayoutCumulativeHeightAt(2))));

			int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 2);
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("mixed-delta-tail-6"), 7));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("mixed-delta-tail-7"), 8));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 2);

			oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			WorldView::NativeOutputRenderLines restitchedLines;
			restitchedLines.push_back(makeRenderLine(QStringLiteral("mixed-delta-old-2"), 3));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("mixed-delta-old-3"), 4));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("mixed-delta-new-a"), 90));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("mixed-delta-new-b"), 91));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("mixed-delta-new-c"), 92));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("mixed-delta-tail-6"), 7));
			restitchedLines.push_back(makeRenderLine(QStringLiteral("mixed-delta-tail-7"), 8));
			view.m_nativeRenderModel->m_nativeRenderLineCache = std::move(restitchedLines);
			view.bumpNativeRuntimeRangeRestitchRenderLineCacheRevision(oldLineCount, false, 0, 2, false, 2, 2,
			                                                           3);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 7);
			view.ensureNativeLayoutCaches(view.m_nativeRenderModel->m_nativeRenderLineCache, 400, 400, 0,
			                              layoutFont);

			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixelsRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeSplitTopHeadTrimPixels, expectedHeadTrimPixels);
			QCOMPARE(view.m_nativeSplitTopHeadTrimLines, 2);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 7);
			QCOMPARE(view.m_nativeLayoutSlots.at(0).visualRows, expectedFirstRows);
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(0).rowsExact), 1);
			QCOMPARE(view.m_nativeLayoutSlots.at(1).visualRows, expectedSecondRows);
			QCOMPARE(static_cast<int>(view.m_nativeLayoutSlots.at(1).rowsExact), 1);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(0), expectedFirstRows * lineAdvance);
			QCOMPARE(view.m_nativeLayoutHeightIndex.heightAt(1), expectedSecondRows * lineAdvance);
			QCOMPARE(view.nativeLayoutForLine(0), firstLayout);
			QCOMPARE(view.nativeLayoutForLine(1), secondLayout);
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(2).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(2)));
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(5).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(5)));
			QCOMPARE(
			    view.m_nativeLayoutSlots.at(6).runtimeLineKey,
			    WorldView::nativeRuntimeLineKey(view.m_nativeRenderModel->m_nativeRenderLineCache.at(6)));
		}

		void constructAndBasicInputOutputSmoke()
		{
			WorldView view;
			view.setInputText(QStringLiteral("north"), true);
			QCOMPARE(view.inputText(), QStringLiteral("north"));

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("line-one"), true);
			const QStringList lines = view.outputLines();
			QVERIFY(!lines.isEmpty());
			QVERIFY(lines.contains(QStringLiteral("line-one")));
		}

		void worldOutputAccessibleFactoryExposesReadOnlyTextInterface()
		{
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(640, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("alpha"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("beta"), true);
			QCoreApplication::processEvents();

			const auto [topBrowser, bottomBrowser] = findSplitOutputBrowsers(view);
			QVERIFY(topBrowser);
			QVERIFY(bottomBrowser);

			QAccessibleInterface *browserAccessible = QAccessible::queryAccessibleInterface(topBrowser);
			QVERIFY(!browserAccessible || !browserAccessible->textInterface());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QCOMPARE(accessible->role(), QAccessible::Terminal);
			QCOMPARE(accessible->text(QAccessible::Name), QStringLiteral("World output"));

			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("alpha\nbeta"));
			int boundaryStart = -1;
			int boundaryEnd   = -1;
			QCOMPARE(textInterface->textAtOffset(0, QAccessible::WordBoundary, &boundaryStart, &boundaryEnd),
			         QStringLiteral("alpha"));
			QCOMPARE(boundaryStart, 0);
			QCOMPARE(boundaryEnd, 5);
			QCOMPARE(
			    textInterface->textAfterOffset(0, QAccessible::WordBoundary, &boundaryStart, &boundaryEnd),
			    QStringLiteral("beta"));
			QCOMPARE(boundaryStart, 6);
			QCOMPARE(boundaryEnd, 10);
			QCOMPARE(textInterface->textAtOffset(-2, QAccessible::WordBoundary, &boundaryStart, &boundaryEnd),
			         QStringLiteral("beta"));
			QCOMPARE(boundaryStart, 6);
			QCOMPARE(boundaryEnd, 10);
			QCOMPARE(
			    textInterface->textAtOffset(0, QAccessible::SentenceBoundary, &boundaryStart, &boundaryEnd),
			    QStringLiteral("alpha"));
			QCOMPARE(boundaryStart, 0);
			QCOMPARE(boundaryEnd, 5);
			QCOMPARE(textInterface->textAfterOffset(0, QAccessible::SentenceBoundary, &boundaryStart,
			                                        &boundaryEnd),
			         QStringLiteral("beta"));
			QCOMPARE(boundaryStart, 6);
			QCOMPARE(boundaryEnd, 10);
			QCOMPARE(textInterface->selectionCount(), 0);

			textInterface->setSelection(0, 2, 8);
			int startOffset = 0;
			int endOffset   = 0;
			QCOMPARE(textInterface->selectionCount(), 1);
			textInterface->selection(0, &startOffset, &endOffset);
			QCOMPARE(startOffset, 2);
			QCOMPARE(endOffset, 8);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("pha\nbe"));

			textInterface->removeSelection(0);
			QCOMPARE(textInterface->selectionCount(), 0);
		}

		void worldOutputAccessibleCanvasExposesTextAndReceivesNotifications()
		{
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(640, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QVERIFY(canvas->isVisible());

			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QCOMPARE(accessible->role(), QAccessible::Terminal);
			QCOMPARE(accessible->text(QAccessible::Name), QStringLiteral("World output"));
			const QAccessible::State state = accessible->state();
			QVERIFY(state.readOnly);
			QVERIFY(state.multiLine);
			QVERIFY(state.selectableText);

			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->characterCount(), 0);

			ScopedAccessibleUpdateCapture capture;

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("alpha"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.at(0).object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.at(0).position, 0);
			QCOMPARE(g_accessibleTextInsertRecords.at(0).text, QStringLiteral("alpha"));
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("alpha"));

			view.clearOutputBuffer();
			QTRY_COMPARE(g_accessibleTextUpdateRecords.size(), 1);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).object, canvas);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).position, 0);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).removedText, QStringLiteral("alpha"));
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).insertedText, QString());
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.at(0).object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.at(0).message, QStringLiteral("alpha"));
			QCOMPARE(g_accessibleValueChangedCount, 0);
		}

		void worldOutputAccessibleCanvasReceivesPartialPromptNotifications()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(640, 360);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			ScopedAccessibleUpdateCapture capture;

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("room"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().text, QStringLiteral("room"));
			g_accessibleTextInsertRecords.clear();
			g_accessibleAnnouncementRecords.clear();

			const QString prompt = QStringLiteral("A Bc 01:00pm 10/10aa 200/200b 300cc 4000dd> ");
			view.updatePartialOutputText(prompt);

			QTRY_COMPARE(view.outputLines().constLast(), prompt);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().position, 4);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().text, QStringLiteral("\n") + prompt);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, prompt);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()),
			         QStringLiteral("room\n") + prompt);

			view.updatePartialOutputText(prompt);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);

			view.clearPartialOutput();
			QTRY_COMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("room"));
			QTRY_VERIFY(!view.m_nativeRuntimeOutputPresentationQueued);
			g_accessibleTextInsertRecords.clear();
			g_accessibleTextUpdateRecords.clear();
			g_accessibleAnnouncementRecords.clear();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("final-line"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().position,
			         sizeToInt(QStringLiteral("room").size()));
			QCOMPARE(g_accessibleTextInsertRecords.constLast().text, QStringLiteral("\nfinal-line"));
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("final-line"));
			QCOMPARE(textInterface->text(0, textInterface->characterCount()),
			         QStringLiteral("room\nfinal-line"));

			resetTestState();
		}

		void worldOutputAccessiblePartialPromptFinalizedAsSameRuntimeLineIsNotAnnouncedTwice()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			qmudInstallWorldOutputAccessibility();

			WorldView             view;
			WorldCommandProcessor processor;
			view.resize(640, 360);
			view.show();
			setTestRuntime(view, runtimeForTest());
			processor.setView(&view);
			processor.setRuntime(runtimeForTest());
			runtimeForTest()->setCommandProcessor(&processor);
			const auto resetProcessor = qScopeGuard(
			    [&processor]
			    {
				    runtimeForTest()->setCommandProcessor(nullptr);
				    processor.setRuntime(nullptr);
			    });
			QObject::connect(runtimeForTest(), &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			QObject::connect(runtimeForTest(), &WorldRuntime::incomingStyledLinePartialReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLinePartialReceived);
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			ScopedAccessibleUpdateCapture capture;

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("room"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			g_accessibleTextInsertRecords.clear();
			g_accessibleAnnouncementRecords.clear();

			const QString prompt = QStringLiteral("A Bc 01:00pm 10/10aa 200/200b 300cc 4000dd> ");
			runtimeForTest()->receiveRawData(prompt.toUtf8());
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, prompt);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()),
			         QStringLiteral("room\n") + prompt);

			g_accessibleTextInsertRecords.clear();
			g_accessibleTextUpdateRecords.clear();
			g_accessibleAnnouncementRecords.clear();

			QVERIFY(view.commitPendingIncomingPartialOutput());
			QCoreApplication::processEvents();

			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()),
			         QStringLiteral("room\n") + prompt);
			Q_UNUSED(resetProcessor);
		}

		void worldOutputAccessiblePartialPromptDoesNotEmitQtSpeechWhenMushReaderOwnsSpeech()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();
			setFakeMushReaderLiveSpeechOwner(true);

			WorldView view;
			view.resize(640, 360);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			ScopedAccessibleUpdateCapture capture;

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("room"), true);
			const QString prompt = QStringLiteral("<mushreader-prompt> ");
			view.updatePartialOutputText(prompt);

			QTRY_COMPARE(view.outputLines().constLast(), prompt);
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()),
			         QStringLiteral("room\n") + prompt);

			resetTestState();
		}

		void worldOutputAccessibleSuppressedPartialUpdatesAdvanceNumericIndex()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(640, 360);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);

			for (int i = 0; i < 200; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("suppressed-partial-baseline-%1").arg(i), true);
			QCoreApplication::processEvents();
			view.primeAccessibleOutputTextState();

			const int baselineCharacterCount = view.m_accessibleOutputCharacterCount;
			QVERIFY(baselineCharacterCount > 0);
			const int                     baselineLineCount = view.m_accessibleOutputLineIndex.lineCount();

			ScopedAccessibleUpdateCapture capture;
			setFakeMushReaderLiveSpeechOwner(true);

			const QString firstPrompt = QStringLiteral("<p> ");
			view.updatePartialOutputText(firstPrompt);
			QTRY_COMPARE(view.m_accessibleOutputCharacterCount,
			             baselineCharacterCount + 1 + sizeToInt(firstPrompt.size()));
			QCOMPARE(view.m_accessibleOutputLineIndex.lineCount(), baselineLineCount + 1);
			QVERIFY(view.m_accessibleOutputLineIndexValid);
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);

			const QString secondPrompt = QStringLiteral("<prompt> ");
			view.updatePartialOutputText(secondPrompt);
			QTRY_COMPARE(view.m_accessibleOutputCharacterCount,
			             baselineCharacterCount + 1 + sizeToInt(secondPrompt.size()));
			QCOMPARE(view.m_accessibleOutputLineIndex.lineCount(), baselineLineCount + 1);
			QVERIFY(view.m_accessibleOutputLineIndexValid);
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);

			resetTestState();
		}

		void worldOutputAccessibleGeometryUsesNativeTextHitTesting()
		{
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(640, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("alpha"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("beta"), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->viewport());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			const QRect characterRect = textInterface->characterRect(0);
			QVERIFY(!characterRect.isEmpty());
			QVERIFY(characterRect.width() < browser->viewport()->width());
			QVERIFY(characterRect.height() < browser->viewport()->height());

			const QPoint firstCharacterPoint(characterRect.left(), characterRect.center().y());
			QCOMPARE(textInterface->offsetAtPoint(firstCharacterPoint), 0);

			const QPoint outsideTextPoint = browser->viewport()->mapToGlobal(
			    QPoint(browser->viewport()->width() - 2,
				       characterRect.center().y() - browser->viewport()->mapToGlobal(QPoint(0, 0)).y()));
			QCOMPARE(textInterface->offsetAtPoint(outsideTextPoint), -1);
		}

		void worldOutputAccessibleScrollToSubstringUsesNativeOutputScroll()
		{
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(640, 240);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 120; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->verticalScrollBar());
			QTRY_VERIFY(browser->verticalScrollBar()->maximum() > 0);
			browser->verticalScrollBar()->setValue(browser->verticalScrollBar()->maximum());
			const int tailScrollValue = browser->verticalScrollBar()->value();
			QVERIFY(tailScrollValue > 0);

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());

			ScopedAccessibleUpdateCapture capture;
			textInterface->scrollToSubstring(0, 8);
			QCoreApplication::processEvents();

			QVERIFY(browser->verticalScrollBar()->value() < tailScrollValue);
			QVERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, 0);
			QCOMPARE(g_accessibleTextSelectionRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("line-000"));
			QCOMPARE(textInterface->cursorPosition(), 0);
		}

		void worldOutputAccessibleScrollToSubstringUsesMushReaderSpeechWhenItOwnsOutput()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();
			setFakeMushReaderLiveSpeechOwner(true);
			QVector<QMudNativePluginRegistry::TestSpeechEvent> speechEvents;
			const ScopedTestStateReset                         resetState;
			QMudNativePluginRegistry::setTestSpeechSink(
			    [&speechEvents](const QMudNativePluginRegistry::TestSpeechEvent &event)
			    { speechEvents.push_back(event); });

			WorldView view;
			view.resize(640, 240);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 120; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("mush-scroll-line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();
			speechEvents.clear();

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			ScopedAccessibleUpdateCapture capture;
			textInterface->scrollToSubstring(0, 16);
			QCoreApplication::processEvents();

			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(g_accessibleTextSelectionRecords.size(), 0);
			QCOMPARE(speechEvents.size(), 1);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("mush-scroll-line-000"));
			QVERIFY(speechEvents.constLast().interrupt);
			QCOMPARE(textInterface->cursorPosition(), 0);
		}

		/** @brief Verifies line and word review of live and retained output from the command input. */
		void outputKeyboardReviewReadsPartialAndRetainedLines()
		{
			resetTestState();
			const QTemporaryDir startupDirectory(QDir(QCoreApplication::applicationDirPath())
			                                         .filePath(QStringLiteral("keyboard-review-XXXXXX")));
			QVERIFY(startupDirectory.isValid());
			qmudInstallWorldOutputAccessibility();
			QVector<QMudNativePluginRegistry::TestSpeechEvent> speechEvents;
			const ScopedTestStateReset                         resetState;
			runtimeForTest()->setStartupDirectory(startupDirectory.path());
			setFakeMushReaderLiveSpeechOwner(true);
			QMudNativePluginRegistry::setTestSpeechSink(
			    [&speechEvents](const QMudNativePluginRegistry::TestSpeechEvent &event)
			    { speechEvents.push_back(event); });
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("2"));

			WorldView             view;
			WorldCommandProcessor processor;
			setTestRuntime(view, runtimeForTest());
			view.setAllTypingToCommandWindow(false);
			processor.setView(&view);
			processor.setRuntime(runtimeForTest());
			runtimeForTest()->setCommandProcessor(&processor);
			const auto resetProcessor = qScopeGuard(
			    [&processor]
			    {
				    runtimeForTest()->setCommandProcessor(nullptr);
				    processor.setRuntime(nullptr);
			    });
			connect(runtimeForTest(), &WorldRuntime::incomingStyledLineReceived, &processor,
			        &WorldCommandProcessor::onIncomingStyledLineReceived);
			connect(runtimeForTest(), &WorldRuntime::incomingStyledLinePartialReceived, &processor,
			        &WorldCommandProcessor::onIncomingStyledLinePartialReceived);
			view.resize(640, 240);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			QPlainTextEdit *const input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			input->setPlainText(QStringLiteral("unsent command"));
			QTextCursor inputCursor = input->textCursor();
			inputCursor.setPosition(3);
			input->setTextCursor(inputCursor);
			QTRY_VERIFY(input->hasFocus());

			const ScopedAccessibleUpdateCapture capture;
			runtimeForTest()->receiveRawData(QByteArrayLiteral("older line\r\ncurrent prompt"));
			QTRY_COMPARE(view.accessibleOutputCharacterCount(view.nativeOutputRenderLines()), 25);
			QCoreApplication::processEvents();
			speechEvents.clear();

			constexpr auto modifiers = Qt::ControlModifier | Qt::MetaModifier | Qt::ShiftModifier;
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(speechEvents.size(), 1);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("current prompt"));
			QVERIFY(speechEvents.constLast().interrupt);
			QCOMPARE(view.accessibleOutputCursorPosition(), 11);
			QVERIFY(!g_accessibleTextCursorRecords.isEmpty());
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, 11);
			QTest::keyClick(input, Qt::Key_End, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("prompt"));
			QCOMPARE(view.accessibleOutputCursorPosition(), 25);
			QTest::keyClick(input, Qt::Key_Left, modifiers);
			QCOMPARE(view.accessibleOutputCursorPosition(), 19);
			QTest::keyClick(input, Qt::Key_Left, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("current"));
			QCOMPARE(view.accessibleOutputCursorPosition(), 11);
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("older line"));
			QTest::keyClick(input, Qt::Key_Right, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("line"));
			QCOMPARE(view.accessibleOutputCursorPosition(), 6);
			QTest::keyClick(input, Qt::Key_Home, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("older line"));
			QVERIFY(speechEvents.constLast().interrupt);
			QCOMPARE(view.accessibleOutputCursorPosition(), 0);

			QTest::keyClick(input, Qt::Key_Down, modifiers);
			QTest::keyClick(input, Qt::Key_Right, modifiers);
			QCOMPARE(view.accessibleOutputCursorPosition(), 19);
			int        cursorWhileReserved = -1;
			const auto reservation =
			    connect(runtimeForTest(), &WorldRuntime::partialOutputPresentationReserved, &view,
				        [&view, &cursorWhileReserved]
				        { cursorWhileReserved = view.accessibleOutputCursorPosition(); });
			const auto disconnectReservation =
			    qScopeGuard([reservation] { QObject::disconnect(reservation); });
			runtimeForTest()->receiveRawData(QByteArrayLiteral("\r\nnext line\r\n"));
			QTRY_COMPARE(view.accessibleOutputText(view.nativeOutputRenderLines(), 0, 100),
			             QStringLiteral("current prompt\nnext line"));
			QCOMPARE(cursorWhileReserved, 19);
			QCOMPARE(view.accessibleOutputCursorPosition(), 8);
			QTest::keyClick(input, Qt::Key_Down, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("next line"));
			QCOMPARE(view.accessibleOutputCursorPosition(), 15);
			QTest::keyClick(input, Qt::Key_Space, modifiers);
			QVERIFY(!view.m_outputKeyboardReview.has_value());
			QCOMPARE(view.accessibleOutputCursorPosition(), 24);

			runtimeForTest()->receiveRawData(QByteArrayLiteral("ending line\r\n\r\n"));
			QTRY_COMPARE(view.accessibleOutputText(view.nativeOutputRenderLines(), 0, 100),
			             QStringLiteral("ending line\n"));
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("Blank"));
			QVERIFY(speechEvents.constLast().interrupt);
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("ending line"));
			QTest::keyClick(input, Qt::Key_Down, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("Blank"));
			QVERIFY(speechEvents.constLast().interrupt);
			QCOMPARE(view.accessibleOutputCursorPosition(), 12);

			QVERIFY(input->hasFocus());
			QVERIFY(!view.isScrollbackSplitActive());
			QVERIFY(!view.hasOutputSelection());
			QCOMPARE(input->toPlainText(), QStringLiteral("unsent command"));
			QCOMPARE(input->textCursor().position(), 3);

			// A replacement moves the pending Find caret to the start of the line.
			setTestWorldAttribute(QStringLiteral("carriage_return_clears_line"), QStringLiteral("1"));
			runtimeForTest()->receiveRawData(QByteArrayLiteral("first target last"));
			QTRY_COMPARE(view.outputLines().constLast(), QStringLiteral("first target last"));
			view.selectOutputRange(sizeToInt(view.nativeOutputRenderLines().size()) - 1, 6, 12);
			runtimeForTest()->receiveRawData(QByteArrayLiteral("\rfirst new target last"));
			QTRY_COMPARE(view.outputLines().constLast(), QStringLiteral("first new target last"));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QVERIFY(view.m_outputKeyboardReview && view.m_outputKeyboardReview->pendingFind);
			QTest::keyClick(input, Qt::Key_Right, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("new"));

			// Deleting the reviewed partial line ends keyboard review.
			runtimeForTest()->deleteLines(1);
			QTRY_COMPARE(view.outputLines().constLast(), QString());
			QVERIFY(!view.m_outputKeyboardReview);
			QCOMPARE(view.accessibleOutputCursorPosition(),
			         view.accessibleOutputCharacterCount(view.nativeOutputRenderLines()));
			runtimeForTest()->receiveRawData(QByteArrayLiteral("next completed line\r\n"));
			QTRY_COMPARE(view.outputLines().constLast(), QStringLiteral("next completed line"));
			QVERIFY(!view.m_outputKeyboardReview);
		}

		/** @brief Verifies conditional defaults and the normal shortcut override path. */
		void outputKeyboardReviewUsesMushReaderDefaultsAndExplicitOverrides()
		{
			resetTestState();
			const ScopedTestStateReset        resetState;
			const ScopedAccessibleActiveState accessibilityInactive(false);
			AppController                     app;
			QMudNativePluginRegistry::setTestSpeechSink(
			    [](const QMudNativePluginRegistry::TestSpeechEvent &) {});
			WorldView view;
			setTestRuntime(view, runtimeForTest());
			appendRuntimeOutputText(view, QStringLiteral("visible line"), {}, false, true);
			QPlainTextEdit *const input = view.inputEditor();
			QVERIFY(input);

			constexpr auto modifiers = Qt::ControlModifier | Qt::MetaModifier | Qt::ShiftModifier;
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QVERIFY(!view.m_outputKeyboardReview.has_value());
			setFakeMushReaderLiveSpeechOwner(true);
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QVERIFY(view.m_outputKeyboardReview.has_value());
			QTest::keyClick(input, Qt::Key_Space, modifiers);
			QVERIFY(!view.m_outputKeyboardReview.has_value());

			setFakeMushReaderLiveSpeechOwner(false);
			app.setGlobalOptionString(QStringLiteral("Shortcut.OutputReviewPreviousLine"),
			                          QStringLiteral("Ctrl+Alt+U"));
			view.applyShortcutPreferences();
			setFakeMushReaderLiveSpeechOwner(true);
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QVERIFY(!view.m_outputKeyboardReview.has_value());
			setFakeMushReaderLiveSpeechOwner(false);
			QTest::keyClick(input, Qt::Key_U, Qt::ControlModifier | Qt::AltModifier);
			QVERIFY(view.m_outputKeyboardReview.has_value());
		}

		/** @brief Verifies Qt accessibility defaults and caret movement with either speech path muted. */
		void outputKeyboardReviewUsesActiveQtAccessibilityDefaults()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.resize(640, 240);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			appendRuntimeOutputText(view, QStringLiteral(" \t"), {}, false, true);
			appendRuntimeOutputText(view, QStringLiteral("visible line"), {}, false, true);
			QCoreApplication::processEvents();

			QPlainTextEdit *const input = view.inputEditor();
			QVERIFY(input);
			QWidget *const canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			const ScopedAccessibleUpdateCapture capture;

			constexpr auto modifiers = Qt::ControlModifier | Qt::MetaModifier | Qt::ShiftModifier;
			const int      bufferEnd = view.accessibleOutputCursorPosition();
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QVERIFY(view.m_outputKeyboardReview.has_value());
			const int visibleLineStart = view.accessibleOutputCursorPosition();
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("visible line"));
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 2);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("Blank"));

			QVERIFY(
			    QMudNativePluginRegistry::handleMushReaderCommand(runtimeForTest(), QStringLiteral("tts")));
			QVERIFY(!runtimeForTest()->isQtAccessibilitySpeechEnabled());
			g_accessibleTextCursorRecords.clear();
			QTest::keyClick(input, Qt::Key_Down, modifiers);
			QCOMPARE(view.accessibleOutputCursorPosition(), visibleLineStart);
			QCOMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, visibleLineStart);
			QTest::keyClick(input, Qt::Key_Space, modifiers);
			QVERIFY(!view.m_outputKeyboardReview.has_value());
			QCOMPARE(view.accessibleOutputCursorPosition(), bufferEnd);
			QCOMPARE(g_accessibleTextCursorRecords.size(), 2);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, bufferEnd);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 2);

			setTestQtAccessibilitySpeechEnabled(true);
			setFakeMushReaderLiveSpeechOwner(true);
			QMudNativePluginRegistry::setTestSpeechSink(
			    [](const QMudNativePluginRegistry::TestSpeechEvent &) {});
			QVERIFY(
			    QMudNativePluginRegistry::handleMushReaderCommand(runtimeForTest(), QStringLiteral("tts")));
			QVERIFY(!runtimeForTest()->isMushReaderSpeechEnabled());
			g_accessibleTextCursorRecords.clear();
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QVERIFY(view.m_outputKeyboardReview.has_value());
			QCOMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, visibleLineStart);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 2);
		}

		/** @brief Verifies that Buffer End and Return to Live control independent positions. */
		void outputKeyboardReviewReturnToLivePreservesViewport()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			qmudInstallWorldOutputAccessibility();
			setTestWorldAttribute(QStringLiteral("ctrl_z_goes_to_end_of_buffer"), QStringLiteral("1"));

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.resize(640, 240);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			for (int line = 0; line < 100; ++line)
				appendRuntimeOutputText(view, QStringLiteral("line %1").arg(line), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(view.setOutputScroll(-1, true), 0);

			QPlainTextEdit *const input = view.inputEditor();
			QVERIFY(input);
			QWidget *const canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *const accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *const textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			const ScopedAccessibleUpdateCapture capture;
			constexpr auto modifiers = Qt::ControlModifier | Qt::MetaModifier | Qt::ShiftModifier;
			QVERIFY(!view.isScrollbackSplitActive());
			const int bufferEnd = view.accessibleOutputCursorPosition();
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			const int reviewPosition = view.accessibleOutputCursorPosition();
			QVERIFY(reviewPosition < bufferEnd);
			QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
			QCOMPARE(view.accessibleOutputCursorPosition(), reviewPosition);

			QCOMPARE(view.setOutputScroll(0, true), 0);
			QVERIFY(view.isScrollbackSplitActive());
			QCOMPARE(textInterface->cursorPosition(), 0);
			const int           scrollPosition = view.outputScrollPosition();
			QTextBrowser *const scrollback     = findSplitOutputBrowsers(view).first;
			QVERIFY(scrollback);
			g_accessibleTextCursorRecords.clear();
			g_accessibleAnnouncementRecords.clear();
			QTest::keyClick(scrollback->viewport(), Qt::Key_PageDown);
			QVERIFY(view.outputScrollPosition() > scrollPosition);
			const int pageCursor = textInterface->cursorPosition();
			QVERIFY(pageCursor > 0 && pageCursor < reviewPosition);
			QCOMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, pageCursor);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message,
			         textInterface->textAtOffset(pageCursor, QAccessible::LineBoundary, nullptr, nullptr));

			QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(view.accessibleOutputCursorPosition(), reviewPosition);
			g_accessibleTextCursorRecords.clear();
			g_accessibleAnnouncementRecords.clear();
			textInterface->scrollToSubstring(0, 6);
			QCOMPARE(view.outputScrollPosition(), scrollPosition);
			QCOMPARE(textInterface->cursorPosition(), 0);
			QCOMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("line 0"));

			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(textInterface->textAtOffset(textInterface->cursorPosition(), QAccessible::LineBoundary,
			                                     nullptr, nullptr),
			         QStringLiteral("line 98"));
			g_accessibleTextCursorRecords.clear();
			g_accessibleAnnouncementRecords.clear();
			QTest::keyClick(input, Qt::Key_Space, modifiers);
			QVERIFY(view.isScrollbackSplitActive());
			QCOMPARE(view.outputScrollPosition(), scrollPosition);
			QCOMPARE(view.accessibleOutputCursorPosition(), bufferEnd);
			QCOMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, bufferEnd);
			QVERIFY(g_accessibleAnnouncementRecords.isEmpty());

			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(view.accessibleOutputCursorPosition(), reviewPosition);
			QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
			QVERIFY(!view.isScrollbackSplitActive());
			QVERIFY(view.outputScrollPosition() > scrollPosition);
			QCOMPARE(view.accessibleOutputCursorPosition(), reviewPosition);

			g_accessibleTextCursorRecords.clear();
			textInterface->setCursorPosition(0);
			QCOMPARE(textInterface->cursorPosition(), 0);
			QCOMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, 0);
			QVERIFY(view.m_outputKeyboardReview);
			QCOMPARE(view.m_outputKeyboardReview->position.line, 99);
			g_accessibleTextCursorRecords.clear();
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QVERIFY(view.m_outputKeyboardReview);
			QCOMPARE(view.m_outputKeyboardReview->position.line, 98);
			const int resumedReview = textInterface->cursorPosition();
			QCOMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, resumedReview);

			QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
			textInterface->setCursorPosition(bufferEnd);
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(textInterface->cursorPosition(), bufferEnd);
			g_accessibleTextCursorRecords.clear();
			appendRuntimeOutputText(view, QStringLiteral("new live line"), {}, false, true);
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, resumedReview);
			QCOMPARE(textInterface->cursorPosition(), resumedReview);

			textInterface->setCursorPosition(0);
			QTest::keyClick(input, Qt::Key_Space, modifiers);
			QVERIFY(!view.m_outputKeyboardReview);
			QCOMPARE(textInterface->cursorPosition(), 0);
		}

		/** @brief Verifies that extending an open output line leaves existing review fragments valid. */
		void outputKeyboardReviewAppendKeepsExistingFragment()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			WorldRuntime *const        runtime = runtimeForTest();
			WorldView                  view;
			setTestRuntime(view, runtime);
			bool      appending = false;
			bool      sawAppend = false;
			WorldView observer;
			observer.setRuntimeObserver(runtime);
			runtime->addLine(QStringLiteral("first "), WorldRuntime::LineOutput, false);
			runtime->addLine(QStringLiteral("second"), WorldRuntime::LineOutput, false);
			view.moveOutputKeyboardReview(WorldView::OutputReviewAction::PreviousWord);
			QVERIFY(view.m_outputKeyboardReview);
			QCOMPARE(view.m_outputKeyboardReview->position.column, 6);
			const qint64 source = view.m_outputKeyboardReview->source.lineNumber;
			connect(runtime, &WorldRuntime::outputRenderDeltaCommitted, &observer,
			        [&]
			        {
				        if (!appending)
					        return;
				        sawAppend = true;
				        QVERIFY(view.m_outputKeyboardReview);
				        QVERIFY(!view.m_outputKeyboardReview->needsSourceResolution);
			        });
			appending = true;
			runtime->addLine(QStringLiteral(" third"), WorldRuntime::LineOutput, true);
			QCOMPARE(view.nativeOutputRenderLines().last().text, QStringLiteral("first second third"));
			QVERIFY(sawAppend);
			QVERIFY(view.m_outputKeyboardReview);
			QCOMPARE(view.m_outputKeyboardReview->position.column, 6);
			QCOMPARE(view.m_outputKeyboardReview->source.lineNumber, source);
		}

		/** @brief Keeps the review caret on its row when the timestamp prefix is removed. */
		void outputKeyboardReviewKeepsLineWhenTimestampIsRemoved()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			WorldRuntime *const        runtime         = runtimeForTest();
			const QString              timestampOption = QStringLiteral("timestamp_output");
			runtime->setWorldAttribute(timestampOption, QStringLiteral("[stamp] "));
			WorldView view;
			setTestRuntime(view, runtime);
			runtime->addLine(QStringLiteral("older line"), WorldRuntime::LineOutput, true);
			runtime->addLine(QStringLiteral("newest line"), WorldRuntime::LineOutput, true);
			view.moveOutputKeyboardReview(WorldView::OutputReviewAction::PreviousLine);
			view.moveOutputKeyboardReview(WorldView::OutputReviewAction::PreviousLine);
			QVERIFY(view.m_outputKeyboardReview);
			QCOMPARE(view.m_outputKeyboardReview->source.kind,
			         WorldView::NativeOutputSourceFragmentKind::RuntimeLinePrefix);

			runtime->setWorldAttribute(timestampOption, {});
			view.applyRuntimeSettings();
			const auto &lines = view.nativeOutputRenderLines();
			QCOMPARE(lines.first().text, QStringLiteral("older line"));
			const auto position = view.outputKeyboardReviewPosition(lines);
			QCOMPARE(position.line, 0);
			QCOMPARE(position.column, 0);
		}

		/** @brief Verifies source recovery during a rebuild and review reset after deletion. */
		void outputKeyboardReviewTracksRebuiltAndDeletedSource()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			qmudInstallWorldOutputAccessibility();
			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntime(view, runtime);
			view.resize(640, 240);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			runtime->beginOutputViewMutationBatch();
			for (int line = 0; line < 1024; ++line)
				runtime->addLine(QStringLiteral("history line %1").arg(line), WorldRuntime::LineOutput, true);
			runtime->addLine(QStringLiteral("retained line"), WorldRuntime::LineOutput, true);
			runtime->addLine(QStringLiteral("last target"), WorldRuntime::LineOutput, true);
			runtime->endOutputViewMutationBatch();

			QPlainTextEdit *const input = view.inputEditor();
			QVERIFY(input);
			const ScopedAccessibleUpdateCapture capture;
			constexpr auto modifiers = Qt::ControlModifier | Qt::MetaModifier | Qt::ShiftModifier;
			QTest::keyClick(input, Qt::Key_Left, modifiers);
			QVERIFY(view.m_outputKeyboardReview);
			QCOMPARE(view.m_outputKeyboardReview->position.column, 5);
			const qint64 targetSource = view.m_outputKeyboardReview->source.lineNumber;
			const int    originalRow  = view.m_outputKeyboardReview->position.line;

			const qint64 firstSource = runtime->lines().first().lineNumber;
			runtime->beginOutputViewMutationBatch();
			const bool inserted = runtime->writeLuaCallbackOutputAtLineAnchor(
			    firstSource, 1, 1, false, QStringLiteral("inserted earlier"), WorldRuntime::LineNote, {},
			    true, 2);
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = false;
			runtime->endOutputViewMutationBatch();
			QVERIFY(inserted);
			const auto &lines = view.nativeOutputRenderLines();
			QCOMPARE(lines.at(originalRow + 1).text, QStringLiteral("last target"));
			const auto rebuilt = view.outputKeyboardReviewPosition(lines);
			QCOMPARE(rebuilt.line, originalRow + 1);
			QCOMPARE(rebuilt.column, 5);
			QCOMPARE(view.m_outputKeyboardReview->source.lineNumber, targetSource);

			runtime->deleteLines(1);
			const auto &remaining = view.nativeOutputRenderLines();
			QCOMPARE(remaining.last().text, QStringLiteral("retained line"));
			QVERIFY(!view.m_outputKeyboardReview);

			runtime->addLine(QStringLiteral("next line"), WorldRuntime::LineOutput, true);
			QCOMPARE(view.nativeOutputRenderLines().last().text, QStringLiteral("next line"));
			QVERIFY(!view.m_outputKeyboardReview);
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QVERIFY(view.m_outputKeyboardReview);
			QCOMPARE(view.m_outputKeyboardReview->source.lineNumber, runtime->lines().last().lineNumber);

			runtime->beginOutputViewMutationBatch();
			runtime->deleteLines(2);
			runtime->addLine(QStringLiteral("batched successor"), WorldRuntime::LineOutput, true);
			runtime->endOutputViewMutationBatch();
			QCOMPARE(view.nativeOutputRenderLines().last().text, QStringLiteral("batched successor"));
			QVERIFY(!view.m_outputKeyboardReview);
		}

		void worldOutputAccessibleScrollToSubstringTailReviewClearsOnLiveAppend()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(640, 240);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("visible-tail-review-line"), true);
			QCoreApplication::processEvents();

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());

			ScopedAccessibleUpdateCapture capture;
			textInterface->scrollToSubstring(0, sizeToInt(QStringLiteral("visible-tail").size()));
			QCoreApplication::processEvents();

			QVERIFY(!view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewTargetKind,
			         WorldView::AccessibleOutputReviewTargetKind::Transient);
			QCOMPARE(textInterface->cursorPosition(), 0);
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, 0);

			g_accessibleTextCursorRecords.clear();
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("new-live-output"), true);
			QCoreApplication::processEvents();

			QVERIFY(!view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewTargetKind,
			         WorldView::AccessibleOutputReviewTargetKind::None);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());
			QVERIFY(!g_accessibleTextCursorRecords.isEmpty());
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, textInterface->characterCount());

			resetTestState();
		}

		void transientReviewStateClearsOnPresentationWhenQtAccessibilityInactive()
		{
			resetTestState();
			const ScopedTestStateReset        resetState;
			const ScopedAccessibleActiveState accessibleActive(false);
			QMudNativePluginRegistry::setTestSpeechSink(
			    [](const QMudNativePluginRegistry::TestSpeechEvent &) {});
			setFakeMushReaderLiveSpeechOwner(true);

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("inactive-transient-review-line"),
			                                            true);
			QCoreApplication::processEvents();

			const WorldView::NativeOutputRenderLines &lines = view.nativeOutputRenderLines();
			QVERIFY(!lines.isEmpty());
			view.notifyAccessibleOutputReviewRangeTarget(
			    lines, 0, 0, -1, -1, WorldView::AccessibleOutputReviewTargetKind::Transient);

			QVERIFY(view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewTargetKind,
			         WorldView::AccessibleOutputReviewTargetKind::Transient);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("inactive-live-output"), true);
			QCoreApplication::processEvents();

			QVERIFY(!view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewTargetKind,
			         WorldView::AccessibleOutputReviewTargetKind::None);
		}

		/**
		 * @brief Verifies inactive Qt accessibility releases incremental state without dropping native review state.
		 */
		void inactiveQtAccessibilityReleasesIncrementalStateButKeepsNativeReviewState()
		{
			resetTestState();
			const ScopedTestStateReset        resetState;
			const ScopedAccessibleActiveState accessibleActive(false);

			WorldView                         view;
			view.m_accessibleOutputLineIndex.reset({4096});
			view.m_accessibleOutputLineIndexRevision = 42;
			view.m_accessibleOutputLineIndexValid    = true;
			view.m_accessibleOutputPendingTextEdits.push_back(
			    {0, QStringLiteral("old"), QStringLiteral("new"), true, true});
			view.m_accessibleOutputReviewActive = true;
			view.m_accessibleOutputReviewTargetKind =
			    WorldView::AccessibleOutputReviewTargetKind::SplitTopPane;

			view.notifyAccessibleOutputPresented({});

			QVERIFY(view.m_accessibleOutputLineIndex.isEmpty());
			QVERIFY(!view.m_accessibleOutputLineIndexValid);
			QCOMPARE(view.m_accessibleOutputLineIndexRevision, quint64{0});
			QVERIFY(view.m_accessibleOutputPendingTextEdits.isEmpty());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewTargetKind,
			         WorldView::AccessibleOutputReviewTargetKind::SplitTopPane);
		}

		/**
		 * @brief Verifies switching equal-revision render models cannot reuse another world's accessibility state.
		 */
		void switchingRuntimeObserverClearsAccessibilityStateForEqualRevisionModel()
		{
			resetTestState();
			const ScopedTestStateReset resetState;

			WorldRuntime *const        firstRuntime  = runtimeForTest(1);
			WorldRuntime *const        secondRuntime = runtimeForTest(2);
			firstRuntime->addLine(QStringLiteral("first-world-output"), WorldRuntime::LineOutput, true);
			secondRuntime->addLine(QStringLiteral("second-world-output"), WorldRuntime::LineOutput, true);

			WorldView view;
			setTestRuntimeObserver(view, firstRuntime);
			const WorldView::NativeOutputRenderLines &firstLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(firstLines.size()), 1);
			QCOMPARE(
			    view.accessibleOutputText(firstLines, 0, view.accessibleOutputCharacterCount(firstLines)),
			    QStringLiteral("first-world-output"));
			const quint64 firstRevision = view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;

			view.m_accessibleOutputReviewActive = true;
			view.m_accessibleOutputReviewTargetKind =
			    WorldView::AccessibleOutputReviewTargetKind::SplitTopPane;
			QVERIFY(view.m_accessibleOutputLineIndexValid);
			QCOMPARE(view.m_accessibleOutputLineIndexRevision, firstRevision);

			setTestRuntimeObserver(view, secondRuntime);
			const WorldView::NativeOutputRenderLines &secondLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(secondLines.size()), 1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, firstRevision);
			QVERIFY(!view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewTargetKind,
			         WorldView::AccessibleOutputReviewTargetKind::None);
			QVERIFY(!view.m_accessibleOutputLineIndexValid);

			QCOMPARE(
			    view.accessibleOutputText(secondLines, 0, view.accessibleOutputCharacterCount(secondLines)),
			    QStringLiteral("second-world-output"));
		}

		void worldOutputAccessibleScrollToSubstringUsesTopPaneAfterAutoPauseScroll()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("auto-pause-accessible-line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());

			ScopedAccessibleUpdateCapture capture;
			const QPointF                 localPos(viewport->rect().center());
			const QPointF                 globalPos(viewport->mapToGlobal(localPos.toPoint()));
			for (int i = 0; i < 6 && !view.isScrollbackSplitActive(); ++i)
			{
				QWheelEvent wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
				                    Qt::NoModifier, Qt::NoScrollPhase, false);
				QCoreApplication::sendEvent(viewport, &wheelUp);
				QCoreApplication::processEvents();
			}

			QTRY_VERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QVERIFY(textInterface->cursorPosition() < textInterface->characterCount());

			g_accessibleTextCursorRecords.clear();
			g_accessibleTextSelectionRecords.clear();
			g_accessibleAnnouncementRecords.clear();
			textInterface->scrollToSubstring(0, 8);
			QCoreApplication::processEvents();

			QVERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, 0);
			QCOMPARE(g_accessibleTextSelectionRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message,
			         QStringLiteral("auto-pause-accessible-line-000"));
			QCOMPARE(textInterface->cursorPosition(), 0);
		}

		void worldOutputAccessibleSetOutputScrollSynchronizesReviewCaret()
		{
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(720, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("accessible-set-scroll-line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QCOMPARE(view.setOutputScroll(-1, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());

			ScopedAccessibleUpdateCapture capture;
			QCOMPARE(view.setOutputScroll(0, true), 0);
			QCoreApplication::processEvents();

			QTRY_VERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, 0);
			QCOMPARE(textInterface->cursorPosition(), 0);

			const qsizetype eventsBeforeEnd = g_accessibleTextCursorRecords.size();
			QCOMPARE(view.setOutputScroll(-1, true), 0);
			QCoreApplication::processEvents();

			QTRY_VERIFY(!view.isScrollbackSplitActive());
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), eventsBeforeEnd + 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, textInterface->characterCount());
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());
		}

		void worldOutputAccessiblePageUpAnnouncesReviewLineWithoutLiveOutputEvents()
		{
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(720, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("accessible-review-line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			const QString outputText = textInterface->text(0, textInterface->characterCount());
			QVERIFY(outputText.endsWith(QStringLiteral("accessible-review-line-219")));
			const int lastLineStart = stringIndexToInt(outputText.lastIndexOf(QLatin1Char('\n')) + 1);
			QVERIFY(lastLineStart > 0);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());
			QVERIFY(view.m_accessibleOutputLineIndexValid);

			ScopedAccessibleUpdateCapture capture;
			QTest::keyClick(viewport, Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			const int reviewCursor = textInterface->cursorPosition();
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, reviewCursor);
			QVERIFY(reviewCursor >= 0);
			QVERIFY(reviewCursor < lastLineStart);
			const int     nextBreak  = stringIndexToInt(outputText.indexOf(QLatin1Char('\n'), reviewCursor));
			const int     reviewEnd  = nextBreak < 0 ? sizeToInt(outputText.size()) : nextBreak;
			const QString reviewLine = outputText.mid(reviewCursor, reviewEnd - reviewCursor);
			QVERIFY(view.isScrollbackSplitActive());
			QCOMPARE(view.m_accessibleOutputLineIndex.lineCount(), view.nativeOutputRenderLines().size());
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, reviewLine);
			int atLineStart = -1;
			int atLineEnd   = -1;
			QCOMPARE(textInterface->textAtOffset(reviewCursor, QAccessible::LineBoundary, &atLineStart,
			                                     &atLineEnd),
			         reviewLine);
			QCOMPARE(atLineStart, reviewCursor);
			QCOMPARE(atLineEnd, reviewEnd);
			QCOMPARE(textInterface->textAtOffset(-2, QAccessible::LineBoundary, &atLineStart, &atLineEnd),
			         reviewLine);
			QCOMPARE(atLineStart, reviewCursor);
			QCOMPARE(atLineEnd, reviewEnd);
			const int followingLineStart = reviewEnd + 1;
			QVERIFY(followingLineStart < textInterface->characterCount());
			const int followingNextBreak =
			    stringIndexToInt(outputText.indexOf(QLatin1Char('\n'), followingLineStart));
			const int followingLineEnd =
			    followingNextBreak < 0 ? sizeToInt(outputText.size()) : followingNextBreak;
			const QString followingLine =
			    outputText.mid(followingLineStart, followingLineEnd - followingLineStart);
			int afterLineStart = -1;
			int afterLineEnd   = -1;
			QCOMPARE(textInterface->textAfterOffset(reviewCursor, QAccessible::LineBoundary, &afterLineStart,
			                                        &afterLineEnd),
			         followingLine);
			QCOMPARE(afterLineStart, followingLineStart);
			QCOMPARE(afterLineEnd, followingLineEnd);
			QCOMPARE(
			    textInterface->textAfterOffset(-2, QAccessible::LineBoundary, &afterLineStart, &afterLineEnd),
			    followingLine);
			QCOMPARE(afterLineStart, followingLineStart);
			QCOMPARE(afterLineEnd, followingLineEnd);

			auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QTest::keyClick(splitTop->viewport(), Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 2);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			const int secondReviewCursor = textInterface->cursorPosition();
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, secondReviewCursor);
			QVERIFY(secondReviewCursor >= 0);
			QVERIFY(secondReviewCursor < reviewCursor);
			const int secondNextBreak =
			    stringIndexToInt(outputText.indexOf(QLatin1Char('\n'), secondReviewCursor));
			const int secondReviewEnd = secondNextBreak < 0 ? sizeToInt(outputText.size()) : secondNextBreak;
			const QString secondReviewLine =
			    outputText.mid(secondReviewCursor, secondReviewEnd - secondReviewCursor);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 2);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, secondReviewLine);

			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			topBar->setValue(topBar->maximum());
			const qsizetype eventsBeforeCollapse = g_accessibleTextCursorRecords.size();
			QTest::keyClick(splitTop->viewport(), Qt::Key_PageDown);
			QCoreApplication::processEvents();

			QTRY_VERIFY(!view.isScrollbackSplitActive());
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), eventsBeforeCollapse + 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, textInterface->characterCount());
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 2);
		}

		void worldOutputAccessibleReviewSkipsBarelyVisibleTopLine()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(720, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 120; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("readable-review-line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);

			const WorldView::NativeOutputRenderLines &lines = view.nativeOutputRenderLines();
			QVERIFY(lines.size() > 40);
			constexpr int sliverLine = 30;
			topBar->setValue(view.outputScrollUnitsPerLine() * sliverLine);
			static_cast<void>(view.accessibleOutputReviewLineIndexForTopPane(lines));
			QVERIFY(view.m_nativeLayoutHeightIndex.size() == lines.size());
			const int sliverTarget =
			    static_cast<int>(std::ceil(view.nativeLayoutCumulativeHeightAt(sliverLine + 1))) - 1;
			QVERIFY(sliverTarget > 0);
			QVERIFY(sliverTarget <= topBar->maximum());
			topBar->setValue(sliverTarget);
			view.syncOutputScrollbackReviewState(false);
			QVERIFY(view.isScrollbackSplitActive());

			ScopedAccessibleUpdateCapture capture;
			view.syncOutputScrollbackReviewState();
			QCoreApplication::processEvents();

			constexpr int expectedLine   = sliverLine + 1;
			const int     expectedCursor = view.accessibleOutputOffsetForLine(lines, expectedLine);
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, expectedCursor);
			QCOMPARE(textInterface->cursorPosition(), expectedCursor);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, lines.at(expectedLine).text);
		}

		void worldOutputAccessibleSetCursorPositionMovesReviewCursor()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(720, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 140; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("accessible-cursor-line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			const QString targetLine   = QStringLiteral("accessible-cursor-line-050");
			const QString outputText   = textInterface->text(0, textInterface->characterCount());
			const int     targetCursor = stringIndexToInt(outputText.indexOf(targetLine));
			QVERIFY(targetCursor >= 0);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());

			ScopedAccessibleUpdateCapture capture;
			textInterface->setCursorPosition(targetCursor);
			QCoreApplication::processEvents();

			QVERIFY(view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewTargetKind,
			         WorldView::AccessibleOutputReviewTargetKind::Transient);
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, targetCursor);
			QCOMPARE(textInterface->cursorPosition(), targetCursor);
			QVERIFY(view.isScrollbackSplitActive());
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
		}

		void worldOutputAccessiblePageUpDoesNotSpeakWhenQtAccessibilitySpeechDisabled()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();
			const ScopedTestStateReset resetState;
			setTestQtAccessibilitySpeechEnabled(false);

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("muted-accessible-review-line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());

			ScopedAccessibleUpdateCapture capture;
			QTest::keyClick(viewport, Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QVERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewLastNotifiedCursorOffset, -1);
			int canvasCursorEventCount = 0;
			for (const AccessibleTextCursorRecord &record : g_accessibleTextCursorRecords)
			{
				if (record.object == canvas)
					++canvasCursorEventCount;
			}
			QCOMPARE(canvasCursorEventCount, 0);
			int canvasSelectionEventCount = 0;
			for (const AccessibleTextSelectionRecord &record : g_accessibleTextSelectionRecords)
			{
				if (record.object == canvas)
					++canvasSelectionEventCount;
			}
			QCOMPARE(canvasSelectionEventCount, 0);
			int canvasInsertEventCount = 0;
			for (const AccessibleTextInsertRecord &record : g_accessibleTextInsertRecords)
			{
				if (record.object == canvas)
					++canvasInsertEventCount;
			}
			QCOMPARE(canvasInsertEventCount, 0);
			int canvasUpdateEventCount = 0;
			for (const AccessibleTextUpdateRecord &record : g_accessibleTextUpdateRecords)
			{
				if (record.object == canvas)
					++canvasUpdateEventCount;
			}
			QCOMPARE(canvasUpdateEventCount, 0);
			int canvasAnnouncementEventCount = 0;
			for (const AccessibleAnnouncementRecord &record : g_accessibleAnnouncementRecords)
			{
				if (record.object == canvas)
					++canvasAnnouncementEventCount;
			}
			QCOMPARE(canvasAnnouncementEventCount, 0);
		}

		void worldOutputAccessiblePageUpUsesMushReaderSpeechWhenItOwnsOutput()
		{
			resetTestState();
			const QTemporaryDir startupDirectory(QDir(QCoreApplication::applicationDirPath())
			                                         .filePath(QStringLiteral("keyboard-review-XXXXXX")));
			QVERIFY(startupDirectory.isValid());
			qmudInstallWorldOutputAccessibility();
			QVector<QMudNativePluginRegistry::TestSpeechEvent> speechEvents;
			const ScopedTestStateReset                         resetState;
			runtimeForTest()->setStartupDirectory(startupDirectory.path());
			setFakeMushReaderLiveSpeechOwner(true);
			QMudNativePluginRegistry::setTestSpeechSink(
			    [&speechEvents](const QMudNativePluginRegistry::TestSpeechEvent &event)
			    { speechEvents.push_back(event); });

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("mushreader-review-line-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();
			speechEvents.clear();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			ScopedAccessibleUpdateCapture capture;
			QTest::keyClick(viewport, Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(speechEvents.size(), 1);
			QVERIFY(speechEvents.constLast().interrupt);
			const QString outputText   = textInterface->text(0, textInterface->characterCount());
			const int     reviewCursor = textInterface->cursorPosition();
			const int     nextBreak  = stringIndexToInt(outputText.indexOf(QLatin1Char('\n'), reviewCursor));
			const int     reviewEnd  = nextBreak < 0 ? sizeToInt(outputText.size()) : nextBreak;
			const QString reviewLine = outputText.mid(reviewCursor, reviewEnd - reviewCursor);
			QCOMPARE(speechEvents.constLast().text, reviewLine);

			QPlainTextEdit *const input = view.inputEditor();
			QVERIFY(input);
			constexpr auto modifiers = Qt::ControlModifier | Qt::MetaModifier | Qt::ShiftModifier;
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("mushreader-review-line-219"));
			speechEvents.clear();
			g_accessibleTextCursorRecords.clear();
			QTest::keyClick(viewport, Qt::Key_PageUp);
			QCOMPARE(speechEvents.size(), 1);
			QVERIFY(speechEvents.constLast().interrupt);
			const int scrollbackCursor = textInterface->cursorPosition();
			QCOMPARE(
			    speechEvents.constLast().text,
			    textInterface->textAtOffset(scrollbackCursor, QAccessible::LineBoundary, nullptr, nullptr));
			QCOMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, scrollbackCursor);
			QVERIFY(g_accessibleAnnouncementRecords.isEmpty());

			speechEvents.clear();
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(speechEvents.size(), 1);
			QCOMPARE(speechEvents.constLast().text, QStringLiteral("mushreader-review-line-218"));
		}

		void worldOutputAccessiblePageUpDoesNotNotifyWhenMushReaderSpeechDisabled()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();
			setFakeMushReaderLiveSpeechOwner(true);
			QVector<QMudNativePluginRegistry::TestSpeechEvent> speechEvents;
			const ScopedTestStateReset                         resetState;
			QMudNativePluginRegistry::setTestSpeechSink(
			    [&speechEvents](const QMudNativePluginRegistry::TestSpeechEvent &event)
			    { speechEvents.push_back(event); });
			QVERIFY(
			    QMudNativePluginRegistry::handleMushReaderCommand(runtimeForTest(), QStringLiteral("tts")));
			QVERIFY(!QMudNativePluginRegistry::isMushReaderSpeechEnabled(runtimeForTest()));
			speechEvents.clear();

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("mushreader-speech-off-review-line-%1").arg(i, 3, 10, QLatin1Char('0')),
				    true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());
			QVERIFY(view.m_accessibleOutputLineIndexValid);

			ScopedAccessibleUpdateCapture capture;
			QTest::keyClick(viewport, Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QVERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewLastNotifiedCursorOffset, -1);
			QVERIFY(view.m_accessibleOutputLineIndexValid);
			QCOMPARE(g_accessibleTextCursorRecords.size(), 0);
			QCOMPARE(g_accessibleTextSelectionRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(speechEvents.size(), 0);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());
		}

		void worldOutputAccessibleMushReaderCursorCleanupWorksAfterQtSpeechDisabled()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();
			setTestQtAccessibilitySpeechEnabled(false);
			setFakeMushReaderLiveSpeechOwner(true);
			QVector<QMudNativePluginRegistry::TestSpeechEvent> speechEvents;
			const ScopedTestStateReset                         resetState;
			QMudNativePluginRegistry::setTestSpeechSink(
			    [&speechEvents](const QMudNativePluginRegistry::TestSpeechEvent &event)
			    { speechEvents.push_back(event); });

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("mushreader-muted-qt-review-line-%1").arg(i, 3, 10, QLatin1Char('0')),
				    true);
			QCoreApplication::processEvents();
			speechEvents.clear();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			auto canvasCursorEventCount = [canvas]
			{
				int count = 0;
				for (const AccessibleTextCursorRecord &record : g_accessibleTextCursorRecords)
				{
					if (record.object == canvas)
						++count;
				}
				return count;
			};

			ScopedAccessibleUpdateCapture capture;
			QTest::keyClick(viewport, Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QTRY_VERIFY(view.isScrollbackSplitActive());
			QTRY_COMPARE(canvasCursorEventCount(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(speechEvents.size(), 1);
			QVERIFY(speechEvents.constLast().interrupt);

			auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			topBar->setValue(topBar->maximum());
			QTest::keyClick(splitTop->viewport(), Qt::Key_PageDown);
			QCoreApplication::processEvents();

			QTRY_VERIFY(!view.isScrollbackSplitActive());
			QTRY_COMPARE(canvasCursorEventCount(), 2);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, textInterface->characterCount());
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
		}

		void outputNavigationDoesNotBuildAccessibleReviewOffsetsWhenAccessibilityInactive()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();

			const ScopedAccessibleActiveState accessibleActive(false);

			WorldView                         view;
			view.resize(720, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("inactive-accessible-review-line-%1").arg(i, 3, 10, QLatin1Char('0')),
				    true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());
			QVERIFY(!view.m_accessibleOutputLineIndexValid);

			QTest::keyClick(viewport, Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QVERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QVERIFY(!view.m_accessibleOutputLineIndexValid);
			QCOMPARE(view.m_accessibleOutputReviewLastNotifiedCursorOffset, -1);
		}

		void worldOutputAccessibleInsertNotificationUsesPresentedAppendPayload()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.resize(640, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			const auto [topBrowser, bottomBrowser] = findSplitOutputBrowsers(view);
			QVERIFY(topBrowser);
			QVERIFY(bottomBrowser);
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QCOMPARE(accessible->role(), QAccessible::Terminal);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->characterCount(), 0);

			ScopedAccessibleUpdateCapture capture;

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("alpha"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.at(0).object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.at(0).position, 0);
			QCOMPARE(g_accessibleTextInsertRecords.at(0).text, QStringLiteral("alpha"));
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.at(0).object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.at(0).message, QStringLiteral("alpha"));

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("beta"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 2);
			QCOMPARE(g_accessibleTextInsertRecords.at(1).object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.at(1).position, 5);
			QCOMPARE(g_accessibleTextInsertRecords.at(1).text, QStringLiteral("\nbeta"));
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 2);
			QCOMPARE(g_accessibleAnnouncementRecords.at(1).object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.at(1).message, QStringLiteral("beta"));

			QAccessible::setActive(false);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("gamma"), true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 2);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 2);
			QCOMPARE(g_accessibleValueChangedCount, 0);
		}

		void worldOutputAccessibleObserversDoNotEmitLiveAnnouncements()
		{
			qmudInstallWorldOutputAccessibility();

			WorldRuntime runtime;
			QMudNativePluginRegistry::setQtAccessibilitySpeechEnabled(&runtime, true);
			WorldView primary;
			WorldView observer;
			primary.resize(640, 360);
			observer.resize(640, 360);
			primary.setRuntime(&runtime);
			observer.setRuntimeObserver(&runtime);
			primary.show();
			observer.show();
			QVERIFY(QTest::qWaitForWindowExposed(&primary));
			QVERIFY(QTest::qWaitForWindowExposed(&observer));

			QWidget *const primaryCanvas  = findNativeOutputCanvas(primary);
			QWidget *const observerCanvas = findNativeOutputCanvas(observer);
			QVERIFY(primaryCanvas);
			QVERIFY(observerCanvas);
			QAccessibleInterface *const primaryAccessible =
			    QAccessible::queryAccessibleInterface(primaryCanvas);
			QAccessibleInterface *const observerAccessible =
			    QAccessible::queryAccessibleInterface(observerCanvas);
			QVERIFY(primaryAccessible);
			QVERIFY(observerAccessible);

			ScopedAccessibleUpdateCapture capture;
			runtime.addLine(QStringLiteral("baseline"), WorldRuntime::LineOutput, true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.constFirst().object, primaryCanvas);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constFirst().object, primaryCanvas);
			g_accessibleTextInsertRecords.clear();
			g_accessibleTextUpdateRecords.clear();
			g_accessibleAnnouncementRecords.clear();

			runtime.addLine(QStringLiteral("primary announcement"), WorldRuntime::LineOutput, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.constFirst().object, primaryCanvas);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constFirst().object, primaryCanvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constFirst().message,
			         QStringLiteral("primary announcement"));
			QVERIFY(std::ranges::none_of(g_accessibleTextUpdateRecords,
			                             [observerCanvas](const AccessibleTextUpdateRecord &record)
			                             { return record.object == observerCanvas; }));
			QVERIFY(std::ranges::none_of(g_accessibleAnnouncementRecords,
			                             [observerCanvas](const AccessibleAnnouncementRecord &record)
			                             { return record.object == observerCanvas; }));
			QAccessibleTextInterface *const observerText = observerAccessible->textInterface();
			QVERIFY(observerText);
			QCOMPARE(observerText->text(0, observerText->characterCount()),
			         QStringLiteral("baseline\nprimary announcement"));

			primary.setRuntime(nullptr);
			observer.setRuntimeObserver(nullptr);
		}

		void worldOutputAccessibleLiveEventsSuppressedWhenMushReaderOwnsSpeech()
		{
			qmudInstallWorldOutputAccessibility();
			resetTestState();
			const ScopedTestStateReset resetState;
			setFakeMushReaderLiveSpeechOwner(true);

			WorldView view;
			view.resize(640, 360);
			setTestRuntime(view, runtimeForTest());
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->characterCount(), 0);

			ScopedAccessibleUpdateCapture capture;

			appendRuntimeOutputText(view, QStringLiteral("alpha"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(g_accessibleValueChangedCount, 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("alpha"));

			appendRuntimeOutputText(view, QStringLiteral("beta"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(g_accessibleValueChangedCount, 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("alpha\nbeta"));

			setFakeMushReaderLiveSpeechOwner(false);
			appendRuntimeOutputText(view, QStringLiteral("gamma"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().position,
			         sizeToInt(QStringLiteral("alpha\nbeta").size()));
			QCOMPARE(g_accessibleTextInsertRecords.constLast().text, QStringLiteral("\ngamma"));
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("gamma"));
		}

		void worldOutputAccessibleLiveEventsSuppressedWhenQtAccessibilitySpeechDisabled()
		{
			qmudInstallWorldOutputAccessibility();
			resetTestState();
			const ScopedTestStateReset resetState;
			setTestQtAccessibilitySpeechEnabled(false);

			WorldView view;
			view.resize(640, 360);
			setTestRuntime(view, runtimeForTest());
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->characterCount(), 0);

			ScopedAccessibleUpdateCapture capture;

			appendRuntimeOutputText(view, QStringLiteral("alpha"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(g_accessibleValueChangedCount, 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("alpha"));

			appendRuntimeOutputText(view, QStringLiteral("beta"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(g_accessibleValueChangedCount, 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("alpha\nbeta"));

			setTestQtAccessibilitySpeechEnabled(true);
			appendRuntimeOutputText(view, QStringLiteral("gamma"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().position,
			         sizeToInt(QStringLiteral("alpha\nbeta").size()));
			QCOMPARE(g_accessibleTextInsertRecords.constLast().text, QStringLiteral("\ngamma"));
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("gamma"));
		}

		void worldOutputAccessibleSuppressedEmptyResetKeepsTailAppendBaseline()
		{
			qmudInstallWorldOutputAccessibility();
			resetTestState();
			const ScopedTestStateReset resetState;
			setTestQtAccessibilitySpeechEnabled(false);

			WorldView view;
			view.resize(640, 360);
			setTestRuntime(view, runtimeForTest());
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			ScopedAccessibleUpdateCapture capture;

			appendRuntimeOutputText(view, QStringLiteral("discarded"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);

			runtimeForTest()->replaceOutputLines(QVector<WorldRuntime::LineEntry>{});
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(textInterface->characterCount(), 0);

			appendRuntimeOutputText(view, QStringLiteral("muted"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("muted"));

			setTestQtAccessibilitySpeechEnabled(true);
			appendRuntimeOutputText(view, QStringLiteral("announced"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.constLast().position,
			         sizeToInt(QStringLiteral("muted").size()));
			QCOMPARE(g_accessibleTextInsertRecords.constLast().text, QStringLiteral("\nannounced"));
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("announced"));
		}

		void worldOutputAccessibleSuppressedHeadTrimAnnouncesFirstResumedTailLine()
		{
			qmudInstallWorldOutputAccessibility();
			resetTestState();
			const ScopedTestStateReset resetState;
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("2"));
			setTestQtAccessibilitySpeechEnabled(false);

			WorldView view;
			view.resize(640, 360);
			setTestRuntime(view, runtimeForTest());
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);

			ScopedAccessibleUpdateCapture capture;

			appendRuntimeOutputText(view, QStringLiteral("alpha"), {}, false, true);
			appendRuntimeOutputText(view, QStringLiteral("beta"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("alpha\nbeta"));

			appendRuntimeOutputText(view, QStringLiteral("gamma"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("beta\ngamma"));
			QCOMPARE(view.m_accessibleOutputCharacterCount, sizeToInt(QStringLiteral("beta\ngamma").size()));
			QCOMPARE(view.m_accessibleOutputLineIndex.lineCount(), 2);

			setTestQtAccessibilitySpeechEnabled(true);
			appendRuntimeOutputText(view, QStringLiteral("delta"), {}, false, true);
			QCoreApplication::processEvents();
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("gamma\ndelta"));
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("delta"));
		}

		void worldOutputAccessibleSuppressedHeadRestitchTrimAnnouncesOnlyResumedTailLine()
		{
			qmudInstallWorldOutputAccessibility();
			resetTestState();
			const ScopedTestStateReset resetState;
			setTestQtAccessibilitySpeechEnabled(false);

			WorldView view;
			view.resize(640, 360);
			setTestRuntime(view, runtimeForTest());
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);

			auto makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("trimmed-head"), 1));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("trimmed-fragment"), 2));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("retained-tail"), 3));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("old-tail"), 4));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			view.m_accessibleOutputLineIndexValid = false;

			ScopedAccessibleUpdateCapture capture;
			view.notifyAccessibleOutputPresented(view.m_nativeRenderModel->m_nativeRenderLineCache);
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.recordNativeRenderTextEdit(0, view.nativeRenderTextRange(0, 2), {});
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 2);
			const QVector<QString> previousHead                       = view.nativeRenderTextRange(0, 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache[0].text = QStringLiteral("restitched-head");
			view.recordNativeRenderTextEdit(0, previousHead, view.nativeRenderTextRange(0, 1));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("resumed-tail"), 5));
			view.recordNativeRenderTextEdit(2, {}, view.nativeRenderTextRange(2, 1));
			view.m_accessibleOutputPendingTailAppend = true;
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 2, 0, true);

			setTestQtAccessibilitySpeechEnabled(true);
			view.notifyAccessibleOutputPresented(view.m_nativeRenderModel->m_nativeRenderLineCache);
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, QStringLiteral("resumed-tail"));
		}

		void worldOutputAccessibleSuppressedHeadRestitchTrimUpdatesBaselineIncrementally()
		{
			qmudInstallWorldOutputAccessibility();
			resetTestState();
			const ScopedTestStateReset resetState;
			setTestQtAccessibilitySpeechEnabled(false);

			WorldView view;
			view.resize(640, 360);
			setTestRuntime(view, runtimeForTest());
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);

			auto makeRenderLine = [](const QString &text, const qint64 lineNumber)
			{
				WorldView::NativeOutputRenderLine line;
				line.text                   = text;
				line.fadeTimestamp          = {};
				line.firstRuntimeLineNumber = lineNumber;
				line.lastRuntimeLineNumber  = lineNumber;
				line.flags                  = WorldRuntime::LineOutput;
				return line;
			};

			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("trimmed-head"), 1));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("trimmed-fragment"), 2));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("retained-tail"), 3));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("old-tail"), 4));
			view.m_nativeRenderModel->m_nativeRenderLineCacheValid = true;
			view.m_nativeRenderModel->m_nativeRenderLineCacheSource =
			    WorldView::NativeRenderCacheSource::RuntimeLive;
			view.m_accessibleOutputLineIndexValid = false;

			ScopedAccessibleUpdateCapture capture;
			view.notifyAccessibleOutputPresented(view.m_nativeRenderModel->m_nativeRenderLineCache);
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(
			    view.m_accessibleOutputCharacterCount,
			    sizeToInt(QStringLiteral("trimmed-head\ntrimmed-fragment\nretained-tail\nold-tail").size()));
			QCOMPARE(view.m_accessibleOutputLineIndex.lineCount(), 4);

			const int oldLineCount = sizeToInt(view.m_nativeRenderModel->m_nativeRenderLineCache.size());
			view.recordNativeRenderTextEdit(0, view.nativeRenderTextRange(0, 2), {});
			view.m_nativeRenderModel->m_nativeRenderLineCache.remove(0, 2);
			const QVector<QString> previousHead                       = view.nativeRenderTextRange(0, 1);
			view.m_nativeRenderModel->m_nativeRenderLineCache[0].text = QStringLiteral("restitched-head");
			view.recordNativeRenderTextEdit(0, previousHead, view.nativeRenderTextRange(0, 1));
			view.m_nativeRenderModel->m_nativeRenderLineCache.push_back(
			    makeRenderLine(QStringLiteral("resumed-tail"), 5));
			view.recordNativeRenderTextEdit(2, {}, view.nativeRenderTextRange(2, 1));
			view.bumpNativeRenderLineCacheRevision(WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend,
			                                       oldLineCount, false, 2, 0, true);

			view.notifyAccessibleOutputPresented(view.m_nativeRenderModel->m_nativeRenderLineCache);
			QCOMPARE(g_accessibleTextInsertRecords.size(), 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(view.m_accessibleOutputCharacterCount,
			         sizeToInt(QStringLiteral("restitched-head\nold-tail\nresumed-tail").size()));
			QCOMPARE(view.m_accessibleOutputLineIndex.lineCount(), 3);
			QCOMPARE(view.m_accessibleOutputLineIndex.lineLength(0),
			         sizeToInt(QStringLiteral("restitched-head").size()));
			QCOMPARE(view.m_accessibleOutputLineIndex.lineLength(1),
			         sizeToInt(QStringLiteral("old-tail").size()));
			QCOMPARE(view.m_accessibleOutputLineIndex.lineLength(2),
			         sizeToInt(QStringLiteral("resumed-tail").size()));
		}

		void worldOutputAccessibleNonAppendMutationsEmitExactTextEdits()
		{
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(640, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			const auto [topBrowser, bottomBrowser] = findSplitOutputBrowsers(view);
			QVERIFY(topBrowser);
			QVERIFY(bottomBrowser);
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			QCOMPARE(textInterface->characterCount(), 0);

			ScopedAccessibleUpdateCapture capture;

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("alpha"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleValueChangedCount, 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 0);

			view.clearOutputBuffer();
			QTRY_COMPARE(g_accessibleTextUpdateRecords.size(), 1);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).object, canvas);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).position, 0);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).removedText, QStringLiteral("alpha"));
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).insertedText, QString());
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleValueChangedCount, 0);
			QCOMPARE(g_accessibleTextInsertRecords.size(), 1);
			QCOMPARE(textInterface->characterCount(), 0);

			QVector<WorldRuntime::LineEntry> replacementLines{
			    makeRuntimeLine(QStringLiteral("replacement"), WorldRuntime::LineOutput, true, 1)};
			view.restoreOutputFromPersistedLines(replacementLines);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 2);
			QCOMPARE(g_accessibleTextInsertRecords.at(1).object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.at(1).position, 0);
			QCOMPARE(g_accessibleTextInsertRecords.at(1).text, QStringLiteral("replacement"));
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleValueChangedCount, 0);
			QCOMPARE(g_accessibleTextUpdateRecords.size(), 1);
			QCOMPARE(textInterface->text(0, textInterface->characterCount()), QStringLiteral("replacement"));

			QVector<WorldRuntime::LineEntry> preservedPrefixLines{
			    makeRuntimeLine(QStringLiteral("replacement"), WorldRuntime::LineOutput, true, 1),
			    makeRuntimeLine(QStringLiteral("delta"), WorldRuntime::LineOutput, true, 2)};
			view.restoreOutputFromPersistedLines(preservedPrefixLines);
			QTRY_COMPARE(g_accessibleTextUpdateRecords.size(), 2);
			QCOMPARE(g_accessibleTextUpdateRecords.at(1).object, canvas);
			QCOMPARE(g_accessibleTextUpdateRecords.at(1).position, 0);
			QCOMPARE(g_accessibleTextUpdateRecords.at(1).removedText, QStringLiteral("replacement"));
			QCOMPARE(g_accessibleTextUpdateRecords.at(1).insertedText, QStringLiteral("replacement\ndelta"));
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 2);
			QCOMPARE(g_accessibleAnnouncementRecords.at(1).object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.at(1).message, QStringLiteral("delta"));
			QCOMPARE(textInterface->text(0, textInterface->characterCount()),
			         QStringLiteral("replacement\ndelta"));
		}

		void worldOutputAccessibleHeadTrimAppendEmitsExactTextEdits()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("2"));
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.resize(640, 360);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			const auto [topBrowser, bottomBrowser] = findSplitOutputBrowsers(view);
			QVERIFY(topBrowser);
			QVERIFY(bottomBrowser);
			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QVERIFY(QAccessible::queryAccessibleInterface(canvas));

			ScopedAccessibleUpdateCapture capture;

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("one"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 1);
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 1);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("two"), true);
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 2);
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 2);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("three"), true);
			QTRY_COMPARE(g_accessibleTextUpdateRecords.size(), 1);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).object, canvas);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).position, 0);
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).removedText, QStringLiteral("one\n"));
			QCOMPARE(g_accessibleTextUpdateRecords.at(0).insertedText, QString());
			QTRY_COMPARE(g_accessibleTextInsertRecords.size(), 3);
			QCOMPARE(g_accessibleTextInsertRecords.at(2).object, canvas);
			QCOMPARE(g_accessibleTextInsertRecords.at(2).position, 3);
			QCOMPARE(g_accessibleTextInsertRecords.at(2).text, QStringLiteral("\nthree"));
			QTRY_COMPARE(g_accessibleAnnouncementRecords.size(), 3);
			QCOMPARE(g_accessibleAnnouncementRecords.at(2).object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.at(2).message, QStringLiteral("three"));
			QCOMPARE(g_accessibleValueChangedCount, 0);
			QVERIFY(view.outputLines().contains(QStringLiteral("three")));
			QVERIFY(!view.outputLines().contains(QStringLiteral("one")));
			resetTestState();
		}

		void runtimeObserverUsesSeparatePrimaryOutputBinding()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(runtimeForTest()->view());
			QVERIFY(runtimeForTest()->view() != &view);
			runtimeForTest()->outputText(QStringLiteral("observer-buffer-line"), false, true);
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("observer-buffer-line")));

			view.setRuntime(nullptr);
			QVERIFY(runtimeForTest()->view());
			QVERIFY(runtimeForTest()->view() != &view);

			resetTestState();
		}

		void devicePixelRatioChangeResyncsRuntimeMiniWindowBackingStore()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 360);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			WorldRuntime *const runtime = runtimeForTest();
			QCOMPARE(runtime->windowCreate(QStringLiteral("dpi-sync"), 10, 10, 80, 40, 0, 0,
			                               QColor(10, 20, 30), {}),
			         eOK);
			MiniWindow *const window =
			    WorldRuntimeTestAccess::miniWindow(*runtime, QStringLiteral("dpi-sync"));
			QVERIFY(window);
			const double targetRatio = view.devicePixelRatioF();
			const double staleRatio  = qFuzzyCompare(targetRatio, 1.0) ? 2.0 : 1.0;
			MiniWindowUtils::setDevicePixelRatio(*window, staleRatio);
			QVERIFY(!qFuzzyCompare(window->devicePixelRatio, targetRatio));

			QEvent event(QEvent::DevicePixelRatioChange);
			QCoreApplication::sendEvent(&view, &event);
			QCoreApplication::processEvents();

			QVERIFY(qFuzzyCompare(window->devicePixelRatio, targetRatio));
			QVERIFY(qFuzzyCompare(window->backingSurfaceDevicePixelRatio(), targetRatio));
			QCOMPARE(window->backingSurfaceSize(),
			         MiniWindow::backingStoreSize(window->width, window->height, targetRatio));

			resetTestState();
		}

		void textRectangleAppliedToOutputViewport()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			const QRect fullRect = view.outputTextRectangle();
			QVERIFY2(fullRect.width() > 200,
			         "Baseline output viewport width too small for text-rectangle test.");
			QVERIFY2(fullRect.height() > 200,
			         "Baseline output viewport height too small for text-rectangle test.");

			g_textRectangle.left   = 15;
			g_textRectangle.top    = 11;
			g_textRectangle.right  = 260;
			g_textRectangle.bottom = 210;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();

			const QRect rect = view.outputTextRectangle();
			QCOMPARE(rect.left(), fullRect.left() + g_textRectangle.left);
			QCOMPARE(rect.top(), fullRect.top() + g_textRectangle.top);
			QVERIFY(qAbs(rect.width() - (g_textRectangle.right - g_textRectangle.left)) <= 16);
			QVERIFY(qAbs(rect.height() - (g_textRectangle.bottom - g_textRectangle.top)) <= 16);

			resetTestState();
		}

		void textRectangleSupportsNegativeRightBottomOffsets()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			const int baseWidth  = view.outputTextRectangle().width();
			const int baseHeight = view.outputTextRectangle().height();
			QVERIFY(baseWidth > 80);
			QVERIFY(baseHeight > 80);

			g_textRectangle.left   = 7;
			g_textRectangle.top    = 9;
			g_textRectangle.right  = -13;
			g_textRectangle.bottom = -17;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();

			const QRect rect = view.outputTextRectangle();
			QCOMPARE(rect.width(), baseWidth - g_textRectangle.left - 13);
			QCOMPARE(rect.height(), baseHeight - g_textRectangle.top - 17);

			resetTestState();
		}

		void textRectangleContainsBothSplitPanes()
		{
			resetTestState();

			WorldView view;
			view.resize(920, 660);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			g_textRectangle.left   = 17;
			g_textRectangle.top    = 13;
			g_textRectangle.right  = 320;
			g_textRectangle.bottom = 250;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);

			outputSplitter->setSizes(QList<int>() << 170 << 120);
			QCoreApplication::processEvents();

			const QRect textRect = view.outputTextRectangle();
			QCOMPARE(outputSplitter->geometry().topLeft(), textRect.topLeft());
			QVERIFY(outputSplitter->geometry().width() >= textRect.width());
			QVERIFY(outputSplitter->geometry().height() >= textRect.height());

			QWidget *const outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);

			for (int i = 0; i < outputSplitter->count(); ++i)
			{
				auto *browser = qobject_cast<QTextBrowser *>(outputSplitter->widget(i));
				QVERIFY(browser);
				QWidget *const viewport = browser->viewport();
				QVERIFY(viewport);
				const QRect viewportRect(viewport->mapTo(outputStack, QPoint(0, 0)), viewport->size());
				QVERIFY2(textRect.contains(viewportRect),
				         "Split output viewport escaped configured text rectangle.");
			}

			resetTestState();
		}

		void textRectangleInfoBoundsUseRightBottomEdges()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			g_textRectangle.left   = 19;
			g_textRectangle.top    = 14;
			g_textRectangle.right  = 318;
			g_textRectangle.bottom = 252;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();

			const QRect rect = view.outputTextRectangle();
			QVERIFY(rect.width() > 0);
			QVERIFY(rect.height() > 0);

			const int info290 = rect.left();
			const int info291 = rect.top();
			const int info292 = rect.left() + rect.width();
			const int info293 = rect.top() + rect.height();

			QCOMPARE(info292 - info290, rect.width());
			QCOMPARE(info293 - info291, rect.height());

			resetTestState();
		}

		void textViewportRectangleExcludesOutputScrollbar()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			for (int i = 0; i < 300; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("scrollbar-primer-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			browser->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
			QCoreApplication::processEvents();
			QSplitter *const outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *const outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QTRY_VERIFY(browser->verticalScrollBar()->isVisible());

			const QRect viewportRect(browser->viewport()->mapTo(outputStack, QPoint(0, 0)),
			                         browser->viewport()->size());
			QCOMPARE(view.outputTextViewportRectangleUnreserved(), viewportRect);
			QVERIFY(view.outputTextViewportRectangleUnreserved().width() <
			        view.outputTextRectangleUnreserved().width());

			resetTestState();
		}

		void collapsedScrollbackSplitterHandleIsHidden()
		{
			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QCOMPARE(outputSplitter->handleWidth(), 0);
		}

		void worldOutputResizedNotificationFiresOnResize()
		{
			resetTestState();

			QTemporaryDir temporaryHome;
			QVERIFY(temporaryHome.isValid());
			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			view.resize(900, 640);
			view.show();
			setTestRuntime(view, runtime);
			QCOMPARE(runtime->windowCreate(QStringLiteral("resize-layout"), 0, 0, 80, 20, 5, 0,
			                               QColor(Qt::black), QString()),
			         eOK);
			QCOMPARE(runtime->windowShow(QStringLiteral("resize-layout"), true), eOK);
			QString loadError;
			QVERIFY2(installOutputResizeRecordingPlugin(*runtime, temporaryHome, loadError),
			         qPrintable(loadError));
			QCoreApplication::processEvents();
			QTRY_VERIFY(outputResizeCallbackCount(*runtime) >= 0);

			const int baseline = outputResizeCallbackCount(*runtime);
			view.resize(1020, 700);
			QCoreApplication::processEvents();
			QTRY_COMPARE(outputResizeCallbackCount(*runtime), baseline + 1);
			const QString expectedPresentation =
			    QStringLiteral("%1|%2|%3|%4|%5")
			        .arg(runtime->windowInfo(QStringLiteral("resize-layout"), 6).toBool()
			                 ? QStringLiteral("true")
			                 : QStringLiteral("false"))
			        .arg(runtime->windowInfo(QStringLiteral("resize-layout"), 10).toInt())
			        .arg(runtime->windowInfo(QStringLiteral("resize-layout"), 11).toInt())
			        .arg(runtime->windowInfo(QStringLiteral("resize-layout"), 12).toInt())
			        .arg(runtime->windowInfo(QStringLiteral("resize-layout"), 13).toInt());
			QTRY_COMPARE(outputResizePresentation(*runtime), expectedPresentation);

			resetTestState();
		}

		void worldOutputResizedNotificationCoalescesResizeBurst()
		{
			resetTestState();

			QTemporaryDir temporaryHome;
			QVERIFY(temporaryHome.isValid());
			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			view.resize(900, 640);
			view.show();
			setTestRuntime(view, runtime);
			QString loadError;
			QVERIFY2(installOutputResizeRecordingPlugin(*runtime, temporaryHome, loadError),
			         qPrintable(loadError));
			QCoreApplication::processEvents();
			QTRY_VERIFY(outputResizeCallbackCount(*runtime) >= 0);

			const int baseline = outputResizeCallbackCount(*runtime);

			view.resize(1000, 650);
			view.resize(1040, 680);
			view.resize(1080, 700);

			QCOMPARE(outputResizeCallbackCount(*runtime), baseline);
			QCoreApplication::processEvents();
			QTRY_COMPARE(outputResizeCallbackCount(*runtime), baseline + 1);

			resetTestState();
		}

		void outputScrollApiClampsAndTogglesVisibility()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			for (int i = 0; i < 280; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("scroll-api-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());

			QCOMPARE(view.setOutputScroll(999999, false), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());
			QTRY_VERIFY(!view.outputScrollBarVisible());

			QCOMPARE(view.setOutputScroll(-1, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());
			QTRY_VERIFY(view.outputScrollBarVisible());

			resetTestState();
		}

		void outputKeyboardNavigationStillScrollsWhenAllTypingToCommandWindowEnabled()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			for (int i = 0; i < 320; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("keyboard-scroll-%1").arg(i),
				                                            true);
			view.setAllTypingToCommandWindow(true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());

			QCOMPARE(view.setOutputScroll(0, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->minimum());

			QTest::keyClick(viewport, Qt::Key_PageDown);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.outputScrollPosition() > bar->minimum());

			QTest::keyClick(viewport, Qt::Key_End, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QTest::keyClick(viewport, Qt::Key_Home, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QTRY_COMPARE(view.outputScrollPosition(), bar->minimum());

			resetTestState();
		}

		void outputKeyboardNavigationUsesEffectiveShortcutOverrides()
		{
			resetTestState();
			AppController app;
			app.setGlobalOptionString(QStringLiteral("Shortcut.DisplayStart"), QStringLiteral("PgUp"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyShortcutPreferences();
			QCoreApplication::processEvents();

			for (int i = 0; i < 320; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("output-effective-shortcut-scroll-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());

			int       shortcutTriggerCount = 0;
			QShortcut pageUpShortcut(QKeySequence(QStringLiteral("PageUp")), &view);
			pageUpShortcut.setContext(Qt::ApplicationShortcut);
			connect(&pageUpShortcut, &QShortcut::activated, this,
			        [&shortcutTriggerCount] { ++shortcutTriggerCount; });

			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QTest::keyClick(viewport, Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QCOMPARE(shortcutTriggerCount, 0);
			QTRY_VERIFY(view.isScrollbackSplitActive());
			auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			QTRY_COMPARE(topBar->value(), topBar->minimum());

			resetTestState();
		}

		void outputKeyboardNavigationIgnoresDefaultKeyRemovedByOverride()
		{
			resetTestState();
			AppController app;
			app.setGlobalOptionString(QStringLiteral("Shortcut.DisplayPageUp"), QStringLiteral("Ctrl+Alt+U"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyShortcutPreferences();
			QCoreApplication::processEvents();

			for (int i = 0; i < 520; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("output-removed-default-shortcut-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());

			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QTest::keyClick(viewport, Qt::Key_U, Qt::ControlModifier | Qt::AltModifier);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());
			auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			QTRY_VERIFY(topBar->maximum() > topBar->minimum());
			QTRY_VERIFY(topBar->value() > topBar->minimum());

			const int positionAfterConfiguredShortcut = topBar->value();

			QTest::keyClick(splitTop->viewport(), Qt::Key_PageUp);
			QCoreApplication::processEvents();
			QCOMPARE(topBar->value(), positionAfterConfiguredShortcut);

			QTest::keyClick(splitTop->viewport(), Qt::Key_U, Qt::ControlModifier | Qt::AltModifier);
			QCoreApplication::processEvents();
			QTRY_VERIFY(topBar->value() < positionAfterConfiguredShortcut);

			resetTestState();
		}

		void ctrlCCopiesOutputSelectionWhenAllTypingToCommandWindowEnabled()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.setAllTypingToCommandWindow(true);
			QCoreApplication::processEvents();

			view.setInputText(QStringLiteral("input-copy-target"), true);
			if (QPlainTextEdit *input = view.inputEditor())
				input->selectAll();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("output-copy-target"), true);
			QCoreApplication::processEvents();
			view.selectOutputRange(0, 0, 6);
			QTRY_VERIFY(view.hasOutputSelection());
			QCOMPARE(view.outputSelectionText(), QStringLiteral("output"));

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);

			QGuiApplication::clipboard()->setText(QStringLiteral("clipboard-before-copy"));
			QTest::keyClick(viewport, Qt::Key_C, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QTRY_COMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("output"));

			resetTestState();
		}

		void ctrlCCopiesOutputSelectionWhenInputFocused()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.setAllTypingToCommandWindow(true);
			QCoreApplication::processEvents();

			view.setInputText(QStringLiteral("input-copy-target"), true);
			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->selectAll();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("output-copy-target"), true);
			QCoreApplication::processEvents();
			view.selectOutputRange(0, 0, 6);
			QTRY_VERIFY(view.hasOutputSelection());
			QCOMPARE(view.outputSelectionText(), QStringLiteral("output"));

			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			QGuiApplication::clipboard()->setText(QStringLiteral("clipboard-before-copy"));
			QTest::keySequence(input, QKeySequence::Copy);
			QCoreApplication::processEvents();
			QTRY_COMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("output"));

			resetTestState();
		}

		void ctrlBackspaceDeletesPreviousWordWhenOptionEnabled()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("ctrl_backspace_deletes_last_word"), QStringLiteral("1"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			view.setInputText(QStringLiteral("alpha beta gamma"), true);
			QCOMPARE(view.inputText(), QStringLiteral("alpha beta gamma"));

			int       shortcutTriggerCount = 0;
			QShortcut conflictingShortcut(QKeySequence(QStringLiteral("Ctrl+Backspace")), input);
			conflictingShortcut.setContext(Qt::WidgetWithChildrenShortcut);
			connect(&conflictingShortcut, &QShortcut::activated, this,
			        [&shortcutTriggerCount] { ++shortcutTriggerCount; });

			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());
			QTest::keyClick(input, Qt::Key_Backspace, Qt::ControlModifier);
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), QStringLiteral("alpha beta"));
			QCOMPARE(shortcutTriggerCount, 0);
			resetTestState();
		}

		void ctrlBackspaceRecallsLastHistoryWordWhenDeleteOptionDisabled()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("cast fireball"));
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);

			int       shortcutTriggerCount = 0;
			QShortcut conflictingShortcut(QKeySequence(QStringLiteral("Ctrl+Backspace")), input);
			conflictingShortcut.setContext(Qt::WidgetWithChildrenShortcut);
			connect(&conflictingShortcut, &QShortcut::activated, this,
			        [&shortcutTriggerCount] { ++shortcutTriggerCount; });

			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());
			QTest::keyClick(input, Qt::Key_Backspace, Qt::ControlModifier);
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), QStringLiteral("fireball"));
			QCOMPARE(shortcutTriggerCount, 0);
			resetTestState();
		}

		void pluginAcceleratorOverridesConflictingShortcut()
		{
			resetTestState();

			{
				WorldRuntime *const runtime = runtimeForTest();
				WorldChildWindow    window(QStringLiteral("Accelerator"));
				window.setRuntime(runtime);
				WorldView &view = *window.view();
				view.resize(900, 640);
				view.show();
				view.setAllTypingToCommandWindow(true);
				QCoreApplication::processEvents();

				QPlainTextEdit *input = view.inputEditor();
				QVERIFY(input);
				input->setFocus(Qt::OtherFocusReason);
				QTRY_VERIFY(input->hasFocus());

				constexpr Qt::Key key             = Qt::Key_K;
				const QString     acceleratorText = QStringLiteral("accelerator-ctrl-k");
				QVERIFY(registerOutputAccelerator(*runtime, key, Qt::ControlModifier, false,
				                                  acceleratorText) >= 0);

				int       shortcutTriggerCount = 0;
				QShortcut conflictingShortcut(QKeySequence(QStringLiteral("Ctrl+K")), input);
				conflictingShortcut.setContext(Qt::WidgetWithChildrenShortcut);
				connect(&conflictingShortcut, &QShortcut::activated, this,
				        [&shortcutTriggerCount] { ++shortcutTriggerCount; });

				QTest::keyClick(input, key, Qt::ControlModifier);
				QCoreApplication::processEvents();

				QCOMPARE(view.outputLines().count(acceleratorText), 1);
				QCOMPARE(shortcutTriggerCount, 0);
			}

			resetTestState();
		}

		void pluginAcceleratorOverridesAllTypingDisplayShortcut()
		{
			resetTestState();

			{
				WorldRuntime *const runtime = runtimeForTest();
				WorldChildWindow    window(QStringLiteral("Accelerator"));
				window.setRuntime(runtime);
				WorldView &view = *window.view();
				view.resize(900, 640);
				view.show();
				view.setAllTypingToCommandWindow(true);
				for (int i = 0; i < 120; ++i)
					runtimeOutputForTest(view).appendOutputText(
					    QStringLiteral("accelerator-display-shortcut-%1").arg(i), true);
				QCoreApplication::processEvents();

				QPlainTextEdit *input = view.inputEditor();
				QVERIFY(input);
				input->setFocus(Qt::OtherFocusReason);
				QTRY_VERIFY(input->hasFocus());

				constexpr Qt::Key key             = Qt::Key_PageUp;
				const QString     acceleratorText = QStringLiteral("accelerator-page-up");
				QVERIFY(registerOutputAccelerator(*runtime, key, Qt::NoModifier, false, acceleratorText) >=
				        0);

				QTest::keyClick(input, key);
				QCoreApplication::processEvents();

				QCOMPARE(view.outputLines().count(acceleratorText), 1);
				QVERIFY(!view.isScrollbackSplitActive());
			}

			resetTestState();
		}

		void replaceMacroClearsChangedStateAndMovesCaretToEnd()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("confirm_before_replacing_typing"), QStringLiteral("1"));
			runtimeForTest()->setMacros(
			    {makeMacro(QStringLiteral("F2"), QStringLiteral("replace"), QStringLiteral("look")),
				 makeMacro(QStringLiteral("F3"), QStringLiteral("replace"), QStringLiteral("say"))});

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.setAllTypingToCommandWindow(true);
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			QTest::keyClick(input, Qt::Key_F2);
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), QStringLiteral("look"));
			QCOMPARE(input->textCursor().position(), view.inputText().size());

			const auto sawDialog    = std::make_shared<bool>(false);
			const auto keepWatching = std::make_shared<bool>(true);
			auto       watcher      = std::make_shared<std::function<void()>>();
			*watcher                = [watcher, sawDialog, keepWatching]
			{
				if (!*keepWatching)
					return;
				for (QWidget *widget : QApplication::topLevelWidgets())
				{
					auto *messageBox = qobject_cast<QMessageBox *>(widget);
					if (!messageBox || !messageBox->text().contains(QStringLiteral("Replace your typing of")))
						continue;
					*sawDialog    = true;
					*keepWatching = false;
					messageBox->reject();
					return;
				}
				QTimer::singleShot(10, qApp, [watcher] { (*watcher)(); });
			};
			QTimer::singleShot(0, qApp, [watcher] { (*watcher)(); });

			QTest::keyClick(input, Qt::Key_F3);
			QCoreApplication::processEvents();
			*keepWatching = false;
			QCoreApplication::processEvents();

			QVERIFY(!*sawDialog);
			QCOMPARE(view.inputText(), QStringLiteral("say"));
			QCOMPARE(input->textCursor().position(), view.inputText().size());

			resetTestState();
		}

		void commandOptionShortcutsOverrideConflictingShortcutsWithInputFocus()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("ctrl_p_goes_to_previous_command"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("ctrl_n_goes_to_next_command"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("ctrl_z_goes_to_end_of_buffer"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("north"));
			view.addToHistoryForced(QStringLiteral("south"));
			for (int i = 0; i < 320; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("command-option-input-scroll-%1").arg(i), true);
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());

			int       shortcutTriggerCount = 0;
			QShortcut ctrlPShortcut(QKeySequence(QStringLiteral("Ctrl+P")), &view);
			QShortcut ctrlNShortcut(QKeySequence(QStringLiteral("Ctrl+N")), &view);
			QShortcut ctrlZShortcut(QKeySequence(QStringLiteral("Ctrl+Z")), &view);
			for (QShortcut *shortcut : {&ctrlPShortcut, &ctrlNShortcut, &ctrlZShortcut})
			{
				shortcut->setContext(Qt::ApplicationShortcut);
				connect(shortcut, &QShortcut::activated, this,
				        [&shortcutTriggerCount] { ++shortcutTriggerCount; });
			}

			QTest::keyClick(input, Qt::Key_P, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QCOMPARE(view.inputText(), QStringLiteral("south"));

			QTest::keyClick(input, Qt::Key_P, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QCOMPARE(view.inputText(), QStringLiteral("north"));

			QTest::keyClick(input, Qt::Key_N, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QCOMPARE(view.inputText(), QStringLiteral("south"));

			QCOMPARE(view.setOutputScroll(0, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->minimum());
			QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(shortcutTriggerCount, 0);

			resetTestState();
		}

		void commandOptionShortcutsOverrideConflictingShortcutsWithOutputFocus()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("ctrl_p_goes_to_previous_command"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("ctrl_n_goes_to_next_command"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("ctrl_z_goes_to_end_of_buffer"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("north"));
			view.addToHistoryForced(QStringLiteral("south"));
			for (int i = 0; i < 320; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("command-option-output-scroll-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());

			int       shortcutTriggerCount = 0;
			QShortcut ctrlPShortcut(QKeySequence(QStringLiteral("Ctrl+P")), &view);
			QShortcut ctrlNShortcut(QKeySequence(QStringLiteral("Ctrl+N")), &view);
			QShortcut ctrlZShortcut(QKeySequence(QStringLiteral("Ctrl+Z")), &view);
			for (QShortcut *shortcut : {&ctrlPShortcut, &ctrlNShortcut, &ctrlZShortcut})
			{
				shortcut->setContext(Qt::ApplicationShortcut);
				connect(shortcut, &QShortcut::activated, this,
				        [&shortcutTriggerCount] { ++shortcutTriggerCount; });
			}

			QTest::keyClick(viewport, Qt::Key_P, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QCOMPARE(view.inputText(), QStringLiteral("south"));

			QTest::keyClick(viewport, Qt::Key_P, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QCOMPARE(view.inputText(), QStringLiteral("north"));

			QTest::keyClick(viewport, Qt::Key_N, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QCOMPARE(view.inputText(), QStringLiteral("south"));

			QCOMPARE(view.setOutputScroll(0, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->minimum());
			QTest::keyClick(viewport, Qt::Key_Z, Qt::ControlModifier);
			QCoreApplication::processEvents();
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(shortcutTriggerCount, 0);

			resetTestState();
		}

		void commandOptionShortcutDetectionRequiresEnabledOption()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QKeyEvent ctrlPDisabled(QEvent::ShortcutOverride, Qt::Key_P, Qt::ControlModifier);
			QVERIFY(!view.hasCommandOptionShortcut(&ctrlPDisabled));

			setTestWorldAttribute(QStringLiteral("ctrl_p_goes_to_previous_command"), QStringLiteral("1"));
			view.applyRuntimeSettings();
			QKeyEvent ctrlPEnabled(QEvent::ShortcutOverride, Qt::Key_P, Qt::ControlModifier);
			QVERIFY(view.hasCommandOptionShortcut(&ctrlPEnabled));

			QKeyEvent ctrlShiftP(QEvent::ShortcutOverride, Qt::Key_P,
			                     Qt::ControlModifier | Qt::ShiftModifier);
			QVERIFY(!view.hasCommandOptionShortcut(&ctrlShiftP));

			resetTestState();
		}

		/**
		 * @brief Covers both recall directions at both document ends and existing single-line interior behavior.
		 */
		void historyArrowsRecallAtInputBoundaries_data()
		{
			QTest::addColumn<QString>("form");
			QTest::addColumn<bool>("partialRecall");
			QTest::addColumn<int>("position");
			QTest::addColumn<int>("key");
			for (const QString &form :
			     {QStringLiteral("single"), QStringLiteral("newline"), QStringLiteral("wrapped")})
				for (const bool partial : {false, true})
					for (const int position : {0, -1, 3})
					{
						if (position == 3 && form != QStringLiteral("single"))
							continue;
						for (const int key : {Qt::Key_Up, Qt::Key_Down})
							QTest::addRow("%s-%s-%d-%s", qPrintable(form), partial ? "partial" : "full",
							              position, key == Qt::Key_Up ? "up" : "down")
							    << form << partial << position << key;
					}
		}

		/**
		 * @brief Checks either arrow can recall from either end without changing recall matching or caret placement.
		 */
		void historyArrowsRecallAtInputBoundaries()
		{
			QFETCH(QString, form);
			QFETCH(bool, partialRecall);
			QFETCH(int, position);
			QFETCH(int, key);
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareHistoryArrowView(view, partialRecall));
			const QString command = historyArrowText(form);
			const QString older   = command + QStringLiteral("older");
			const QString newest  = command + QStringLiteral("newest");
			view.addToHistoryForced(older);
			view.addToHistoryForced(newest);
			view.setInputText(command, true);
			QPlainTextEdit *const input = view.inputEditor();
			QCoreApplication::processEvents();
			if (form == QStringLiteral("wrapped"))
			{
				QCOMPARE(input->document()->blockCount(), 1);
				QVERIFY(input->document()->firstBlock().layout()->lineCount() > 1);
			}
			QTextCursor cursor = input->textCursor();
			cursor.setPosition(position < 0 ? boundedSizeToInt(command.size()) : position);
			input->setTextCursor(cursor);
			QTest::keyClick(input, static_cast<Qt::Key>(key));
			QCOMPARE(view.inputText(), partialRecall || key == Qt::Key_Up ? newest : QString());
			QVERIFY(input->textCursor().atEnd());
			if (partialRecall)
				QCOMPARE(view.m_partialCommand, command);
		}

		/**
		 * @brief Covers interior movement in typed and recalled multiline and wrapped commands.
		 */
		void historyArrowsNavigateInputInterior_data()
		{
			QTest::addColumn<QString>("form");
			QTest::addColumn<bool>("partialRecall");
			QTest::addColumn<bool>("recalled");
			QTest::addColumn<bool>("edgeRow");
			QTest::addColumn<int>("key");
			for (const QString &form : {QStringLiteral("newline"), QStringLiteral("wrapped")})
				for (const bool partial : {false, true})
					for (const bool recalled : {false, true})
						for (const bool edgeRow : {false, true})
							for (const int key : {Qt::Key_Up, Qt::Key_Down})
								QTest::addRow("%s-%s-%s-%s-%s", qPrintable(form),
								              partial ? "partial" : "full", recalled ? "recalled" : "typed",
								              edgeRow ? "edge-row" : "middle-row",
								              key == Qt::Key_Up ? "up" : "down")
								    << form << partial << recalled << edgeRow << key;
		}

		/**
		 * @brief Checks vertical navigation and edge-row fallback preserve text and all recall traversal state.
		 */
		void historyArrowsNavigateInputInterior()
		{
			QFETCH(QString, form);
			QFETCH(bool, partialRecall);
			QFETCH(bool, recalled);
			QFETCH(bool, edgeRow);
			QFETCH(int, key);
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareHistoryArrowView(view, partialRecall));
			const QString command = historyArrowText(form);
			view.addToHistoryForced(QStringLiteral("entry older"));
			view.addToHistoryForced(command);
			QPlainTextEdit *const input = view.inputEditor();
			if (recalled)
			{
				if (partialRecall)
				{
					view.setInputText(QStringLiteral("entry"), true);
					QTest::keyClick(input, Qt::Key_Up);
				}
				else
					view.recallPreviousCommand();
			}
			else
				view.setInputText(command, true);
			QCOMPARE(view.inputText(), command);
			QCoreApplication::processEvents();
			if (form == QStringLiteral("wrapped"))
			{
				QCOMPARE(input->document()->blockCount(), 1);
				QVERIFY(input->document()->firstBlock().layout()->lineCount() > 2);
			}
			QTextCursor cursor(input->document());
			if (edgeRow && key == Qt::Key_Down)
			{
				cursor.movePosition(QTextCursor::End);
				cursor.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, 3);
			}
			else
			{
				if (!edgeRow)
					QVERIFY(cursor.movePosition(QTextCursor::Down));
				cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, 3);
			}
			QVERIFY(!cursor.atStart() && !cursor.atEnd());
			input->setTextCursor(cursor);
			QTextCursor expected = cursor;
			if (edgeRow)
				expected.movePosition(key == Qt::Key_Up ? QTextCursor::Start : QTextCursor::End);
			else
				QVERIFY(expected.movePosition(key == Qt::Key_Up ? QTextCursor::Up : QTextCursor::Down));
			const int     historyIndex = view.m_historyIndex;
			const int     partialIndex = view.m_partialIndex;
			const QString prefix       = view.m_partialCommand;
			const bool    inputChanged = view.m_inputChanged;
			QSignalSpy    changes(input, &QPlainTextEdit::textChanged);
			QTest::keyClick(input, static_cast<Qt::Key>(key));
			QCOMPARE(view.inputText(), command);
			QCOMPARE(input->textCursor().position(), expected.position());
			QCOMPARE(view.m_historyIndex, historyIndex);
			QCOMPARE(view.m_partialIndex, partialIndex);
			QCOMPARE(view.m_partialCommand, prefix);
			QCOMPARE(view.m_inputChanged, inputChanged);
			QCOMPARE(changes.count(), 0);
		}

		/**
		 * @brief Covers recall continuation after keyboard and mouse navigation within recalled input.
		 */
		void historyRecallContinuesAfterCaretNavigation_data()
		{
			QTest::addColumn<QString>("form");
			QTest::addColumn<bool>("partialRecall");
			QTest::addColumn<bool>("mouse");
			for (const QString &form : {QStringLiteral("newline"), QStringLiteral("wrapped")})
				for (const bool partial : {false, true})
					for (const bool mouse : {false, true})
						QTest::addRow("%s-%s-%s", qPrintable(form), partial ? "partial" : "full",
						              mouse ? "mouse" : "keyboard")
						    << form << partial << mouse;
		}

		/**
		 * @brief Preserves full-history and prefix traversal through caret movement, direction reversal and exhaustion.
		 */
		void historyRecallContinuesAfterCaretNavigation()
		{
			QFETCH(QString, form);
			QFETCH(bool, partialRecall);
			QFETCH(bool, mouse);
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareHistoryArrowView(view, partialRecall));
			const QString suffix    = historyArrowText(form).mid(5);
			const QString older     = QStringLiteral("entry older") + suffix;
			const QString middle    = QStringLiteral("entry middle") + suffix;
			const QString newest    = QStringLiteral("entry newest") + suffix;
			const QString unrelated = QStringLiteral("unrelated command");
			for (const QString &command : {older, unrelated, middle, newest})
				view.addToHistoryForced(command);
			QPlainTextEdit *const input = view.inputEditor();
			view.setInputText(QStringLiteral("entry"), true);
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), newest);
			QVERIFY(input->textCursor().atEnd());
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), middle);
			QVERIFY(input->textCursor().atEnd());
			QCoreApplication::processEvents();
			const int     historyIndex = view.m_historyIndex;
			const int     partialIndex = view.m_partialIndex;
			const QString prefix       = view.m_partialCommand;
			if (mouse)
			{
				QTextCursor target = input->textCursor();
				target.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, 3);
				const QPoint point = input->cursorRect(target).center();
				QVERIFY(input->viewport()->rect().contains(point));
				QTest::mouseClick(input->viewport(), Qt::LeftButton, Qt::NoModifier, point);
			}
			else
				QTest::keyClick(input, Qt::Key_Left);
			QVERIFY(!input->textCursor().atStart() && !input->textCursor().atEnd());
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), middle);
			QCOMPARE(view.m_historyIndex, historyIndex);
			QCOMPARE(view.m_partialIndex, partialIndex);
			QCOMPARE(view.m_partialCommand, prefix);
			QTextCursor cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), partialRecall ? older : unrelated);
			QVERIFY(input->textCursor().atEnd());
			cursor = input->textCursor();
			cursor.movePosition(QTextCursor::Start);
			input->setTextCursor(cursor);
			QTest::keyClick(input, Qt::Key_Down);
			QCOMPARE(view.inputText(), middle);
			QVERIFY(input->textCursor().atEnd());
			QTest::keyClick(input, Qt::Key_Down);
			QCOMPARE(view.inputText(), newest);
			if (partialRecall)
				QCOMPARE(view.m_partialCommand, QStringLiteral("entry"));
			QTest::keyClick(input, Qt::Key_Down);
			QVERIFY(view.inputText().isEmpty());
			QCOMPARE(view.m_historyIndex, -1);
			QCOMPARE(view.m_partialIndex, -1);
			QVERIFY(view.m_partialCommand.isEmpty());
		}

		/**
		 * @brief Checks forwarded output-pane arrows use the same input caret and recall rules.
		 */
		void forwardedHistoryArrowsNavigateMultilineInput()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareHistoryArrowView(view, false));
			view.setAllTypingToCommandWindow(true);
			view.addToHistoryForced(QStringLiteral("older command"));
			view.addToHistoryForced(historyArrowText(QStringLiteral("newline")));
			QPlainTextEdit *const input = view.inputEditor();
			QTest::keyClick(input, Qt::Key_Up);
			const QString recalled = view.inputText();
			QTextCursor   cursor(input->document());
			QVERIFY(cursor.movePosition(QTextCursor::Down));
			cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, 3);
			input->setTextCursor(cursor);
			QTextBrowser *const output = findVisibleOutputBrowser(view);
			QVERIFY(output);
			output->setFocus();
			QTest::keyClick(output->viewport(), Qt::Key_Up);
			QCOMPARE(view.inputText(), recalled);
			QCOMPARE(input->textCursor().blockNumber(), 0);
			cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);
			output->setFocus();
			QTest::keyClick(output->viewport(), Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("older command"));
		}

		/**
		 * @brief Covers cancellation of replacement after multiline caret movement reaches a document end.
		 */
		void historyArrowReplacementCancellation_data()
		{
			QTest::addColumn<bool>("partialRecall");
			QTest::newRow("full") << false;
			QTest::newRow("partial") << true;
		}

		/**
		 * @brief Leaves typing intact and resets traversal when replacement is canceled at the input boundary.
		 */
		void historyArrowReplacementCancellation()
		{
			QFETCH(bool, partialRecall);
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareHistoryArrowView(view, partialRecall));
			setTestWorldAttribute(QStringLiteral("confirm_before_replacing_typing"), QStringLiteral("1"));
			view.applyRuntimeSettings();
			const QString command = historyArrowText(QStringLiteral("newline"));
			view.addToHistoryForced(command + QStringLiteral(" recalled"));
			view.setInputText(command, true);
			QPlainTextEdit *const input = view.inputEditor();
			QTextCursor           cursor(input->document());
			cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, 3);
			input->setTextCursor(cursor);
			const auto confirmations = std::make_shared<int>(0);
			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    {
				    const auto *messageBox = qobject_cast<const QMessageBox *>(dialog);
				    return messageBox &&
					       messageBox->text().contains(QStringLiteral("Replace your typing of"));
			    },
			    [confirmations](const QDialog *dialog)
			    {
				    auto *messageBox = qobject_cast<QMessageBox *>(const_cast<QDialog *>(dialog));
				    ++*confirmations;
				    messageBox->button(QMessageBox::Cancel)->click();
			    });
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(*confirmations, 0);
			QCOMPARE(view.inputText(), command);
			QVERIFY(input->textCursor().atStart());
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(*confirmations, 1);
			QCOMPARE(view.inputText(), command);
			QCOMPARE(view.m_historyIndex, -1);
			QCOMPARE(view.m_partialIndex, -1);
			QVERIFY(view.m_partialCommand.isEmpty());
		}

		void commandHistoryShortcutsOverrideConflictingShortcutsWithInputFocus()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrow_recalls_partial"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("hitman"));
			view.addToHistoryForced(QStringLiteral("hit 321"));
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());
			view.setInputText(QStringLiteral("hit"), true);

			int       shortcutTriggerCount = 0;
			QShortcut altUpShortcut(QKeySequence(QStringLiteral("Alt+Up")), &view);
			QShortcut altDownShortcut(QKeySequence(QStringLiteral("Alt+Down")), &view);
			for (QShortcut *shortcut : {&altUpShortcut, &altDownShortcut})
			{
				shortcut->setContext(Qt::ApplicationShortcut);
				connect(shortcut, &QShortcut::activated, this,
				        [&shortcutTriggerCount] { ++shortcutTriggerCount; });
			}

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCoreApplication::processEvents();
			QCOMPARE(view.inputText(), QStringLiteral("hit 321"));
			QCOMPARE(shortcutTriggerCount, 0);

			resetTestState();
		}

		void commandHistoryShortcutsOverrideConflictingShortcutsWithOutputFocus()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrow_recalls_partial"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("hitman"));
			view.addToHistoryForced(QStringLiteral("hit 321"));
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("history-output-focus"), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			view.setInputText(QStringLiteral("hit"), true);

			int       shortcutTriggerCount = 0;
			QShortcut altUpShortcut(QKeySequence(QStringLiteral("Alt+Up")), &view);
			QShortcut altDownShortcut(QKeySequence(QStringLiteral("Alt+Down")), &view);
			for (QShortcut *shortcut : {&altUpShortcut, &altDownShortcut})
			{
				shortcut->setContext(Qt::ApplicationShortcut);
				connect(shortcut, &QShortcut::activated, this,
				        [&shortcutTriggerCount] { ++shortcutTriggerCount; });
			}

			QTest::keyClick(viewport, Qt::Key_Up, Qt::AltModifier);
			QCoreApplication::processEvents();
			QCOMPARE(view.inputText(), QStringLiteral("hit 321"));
			QCOMPARE(shortcutTriggerCount, 0);

			resetTestState();
		}

		void commandHistoryShortcutDetectionRequiresEnabledOptionAndExactAltArrow()
		{
			resetTestState();

			WorldView view;
			QKeyEvent altUp(QEvent::ShortcutOverride, Qt::Key_Up, Qt::AltModifier);
			QVERIFY(!view.hasCommandHistoryShortcut(&altUp));

			setTestWorldAttribute(QStringLiteral("alt_arrow_recalls_partial"), QStringLiteral("1"));
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();

			QVERIFY(view.hasCommandHistoryShortcut(&altUp));

			QKeyEvent altDown(QEvent::ShortcutOverride, Qt::Key_Down, Qt::AltModifier);
			QVERIFY(view.hasCommandHistoryShortcut(&altDown));

			QKeyEvent plainUp(QEvent::ShortcutOverride, Qt::Key_Up, Qt::NoModifier);
			QVERIFY(!view.hasCommandHistoryShortcut(&plainUp));

			QKeyEvent ctrlAltUp(QEvent::ShortcutOverride, Qt::Key_Up, Qt::ControlModifier | Qt::AltModifier);
			QVERIFY(!view.hasCommandHistoryShortcut(&ctrlAltUp));

			resetTestState();
		}

		void pluginNumpadAcceleratorRequiresKeypadModifier()
		{
			resetTestState();

			{
				WorldRuntime *const runtime = runtimeForTest();
				WorldChildWindow    window(QStringLiteral("Accelerator"));
				window.setRuntime(runtime);
				WorldView &view = *window.view();
				view.resize(900, 640);
				view.show();
				view.setAllTypingToCommandWindow(true);
				QCoreApplication::processEvents();

				QPlainTextEdit *input = view.inputEditor();
				QVERIFY(input);
				input->setFocus(Qt::OtherFocusReason);
				QTRY_VERIFY(input->hasFocus());

				constexpr Qt::Key key             = Qt::Key_6;
				const QString     acceleratorText = QStringLiteral("accelerator-numpad-6");
				QVERIFY(registerOutputAccelerator(*runtime, key, Qt::AltModifier, true, acceleratorText) >=
				        0);

				int       shortcutTriggerCount = 0;
				QShortcut conflictingShortcut(QKeySequence(QStringLiteral("Alt+6")), input);
				conflictingShortcut.setContext(Qt::WidgetWithChildrenShortcut);
				connect(&conflictingShortcut, &QShortcut::activated, this,
				        [&shortcutTriggerCount] { ++shortcutTriggerCount; });

				QTest::keyClick(input, key, Qt::AltModifier);
				QCoreApplication::processEvents();

				QCOMPARE(view.outputLines().count(acceleratorText), 0);
				QCOMPARE(shortcutTriggerCount, 1);

				QTest::keyClick(input, key, Qt::AltModifier | Qt::KeypadModifier);
				QCoreApplication::processEvents();

				QCOMPARE(view.outputLines().count(acceleratorText), 1);
			}

			resetTestState();
		}

		void ctrlKeypadDigitUsesWorldKeypadInsteadOfCtrlDigitShortcut()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;

			{
				// A bare view (no WorldChildWindow), so sendText is only observed, never sent to a world.
				WorldRuntime *const runtime = runtimeForTest();
				WorldView           view;
				view.resize(900, 640);
				view.show();
				setTestRuntimeObserver(view, runtime);
				view.applyRuntimeSettings();
				QCoreApplication::processEvents();

				QPlainTextEdit *input = view.inputEditor();
				QVERIFY(input);
				input->setFocus(Qt::OtherFocusReason);
				QTRY_VERIFY(input->hasFocus());

				setTestWorldAttribute(QStringLiteral("keypad_enable"), QStringLiteral("1"));
				WorldRuntime::Keypad ctrlTwo;
				ctrlTwo.attributes.insert(QStringLiteral("name"), QStringLiteral("Ctrl+2"));
				ctrlTwo.content = QStringLiteral("open s");
				runtime->setKeypadEntries({ctrlTwo});

				// Stand-ins for MainWindow's "Select World 2/3" actions. Qt retries an
				// unmatched keypad key without Qt::KeypadModifier, which is how Ctrl+Numpad2 reached them.
				int       worldShortcutCount = 0;
				QShortcut selectWorldTwo(QKeySequence(QStringLiteral("Ctrl+2")), input);
				QShortcut selectWorldThree(QKeySequence(QStringLiteral("Ctrl+3")), input);
				for (QShortcut *shortcut : {&selectWorldTwo, &selectWorldThree})
				{
					shortcut->setContext(Qt::WindowShortcut);
					connect(shortcut, &QShortcut::activated, this,
					        [&worldShortcutCount] { ++worldShortcutCount; });
				}
				QSignalSpy sendSpy(&view, &WorldView::sendText);

				QTest::keyClick(input, Qt::Key_2, Qt::ControlModifier | Qt::KeypadModifier);
				QCoreApplication::processEvents();
				QCOMPARE(worldShortcutCount, 0);
				QCOMPARE(sendSpy.count(), 1);
				QCOMPARE(sendSpy.at(0).at(0).toString(), QStringLiteral("open s"));

				// No keypad entry: a blank line is sent and the digit is not typed into the command.
				QTest::keyClick(input, Qt::Key_3, Qt::ControlModifier | Qt::KeypadModifier);
				QCoreApplication::processEvents();
				QCOMPARE(worldShortcutCount, 0);
				QCOMPARE(sendSpy.count(), 2);
				QVERIFY(sendSpy.at(1).at(0).toString().isEmpty());
				QVERIFY(input->toPlainText().isEmpty());

				// The top-row Ctrl+2 still selects the world.
				QTest::keyClick(input, Qt::Key_2, Qt::ControlModifier);
				QCoreApplication::processEvents();
				QCOMPARE(worldShortcutCount, 1);
				QCOMPARE(sendSpy.count(), 2);

				// World keypad off: the digit is typed, and neither the entry nor the shortcut runs.
				setTestWorldAttribute(QStringLiteral("keypad_enable"), QStringLiteral("0"));
				QTest::keyClick(input, Qt::Key_2, Qt::ControlModifier | Qt::KeypadModifier);
				QCoreApplication::processEvents();
				QCOMPARE(worldShortcutCount, 1);
				QCOMPARE(sendSpy.count(), 2);
				QCOMPARE(input->toPlainText(), QStringLiteral("2"));
			}
		}

		void ctrlKeypadOperatorsUseWorldKeypad()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;

			WorldRuntime *const        runtime = runtimeForTest();
			WorldView                  view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();
			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			WorldRuntime::Keypad ctrlPlus;
			ctrlPlus.attributes.insert(QStringLiteral("name"), QStringLiteral("Ctrl++"));
			ctrlPlus.content = QStringLiteral("score");
			runtime->setKeypadEntries({ctrlPlus});
			QSignalSpy                sendSpy(&view, &WorldView::sendText);

			constexpr std::array      keys{Qt::Key_Period, Qt::Key_Slash, Qt::Key_Asterisk, Qt::Key_Minus,
                                      Qt::Key_Plus};
			constexpr Qt::KeyboardModifiers ctrlKeypad = Qt::ControlModifier | Qt::KeypadModifier;
			setTestWorldAttribute(QStringLiteral("keypad_enable"), QStringLiteral("1"));
			for (const Qt::Key key : keys)
				QTest::keyClick(input, key, ctrlKeypad);
			QCOMPARE(sendSpy.count(), 5);
			for (int i = 0; i < 4; ++i)
				QVERIFY(sendSpy.at(i).at(0).toString().isEmpty());
			QCOMPARE(sendSpy.at(4).at(0).toString(), QStringLiteral("score"));
			QVERIFY(input->toPlainText().isEmpty());

			setTestWorldAttribute(QStringLiteral("keypad_enable"), QStringLiteral("0"));
			for (const Qt::Key key : keys)
				QTest::keyClick(input, key, ctrlKeypad);
			QCOMPARE(sendSpy.count(), 5);
			QCOMPARE(input->toPlainText(), QStringLiteral("./*-+"));
		}

		void ctrlKeypadFromOutputTypesInCommandInputWhenKeypadIsOff()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;

			WorldView                  view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.setAllTypingToCommandWindow(false);
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();
			setTestWorldAttribute(QStringLiteral("keypad_enable"), QStringLiteral("0"));

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			browser->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(!input->hasFocus());
			QSignalSpy sendSpy(&view, &WorldView::sendText);

			QTest::keyClick(browser->viewport(), Qt::Key_2, Qt::ControlModifier | Qt::KeypadModifier);
			QCOMPARE(input->toPlainText(), QStringLiteral("2"));
			QTRY_VERIFY(input->hasFocus());
			QCOMPARE(sendSpy.count(), 0);
		}

		void ctrlKeypadLeavesShortcutsAloneInObserverWindow()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;

			WorldView                  view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			setTestWorldAttribute(QStringLiteral("keypad_enable"), QStringLiteral("1"));
			QCoreApplication::processEvents();
			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			browser->setFocus(Qt::OtherFocusReason);

			int       worldShortcutCount = 0;
			QShortcut selectWorldTwo(QKeySequence(QStringLiteral("Ctrl+2")), &view);
			connect(&selectWorldTwo, &QShortcut::activated, this,
			        [&worldShortcutCount] { ++worldShortcutCount; });
			QSignalSpy sendSpy(&view, &WorldView::sendText);

			QTest::keyClick(browser->viewport(), Qt::Key_2, Qt::ControlModifier | Qt::KeypadModifier);
			QCOMPARE(worldShortcutCount, 0);
			QCOMPARE(sendSpy.count(), 1);

			// "New Window" views cannot send commands, so the key stays with the shortcut.
			view.setPassiveBufferView(true);
			QTest::keyClick(browser->viewport(), Qt::Key_2, Qt::ControlModifier | Qt::KeypadModifier);
			QCOMPARE(worldShortcutCount, 1);
			QCOMPARE(sendSpy.count(), 1);
		}

		void customShortcutWinsOverCtrlKeypadKey()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			AppController              app;
			app.setGlobalOptionString(QStringLiteral("Shortcut.Mapper"), QStringLiteral("Ctrl+5"));
			app.setGlobalOptionString(QStringLiteral("Shortcut.DisplayStart"), QStringLiteral("Ctrl+6"));
			app.setGlobalOptionString(QStringLiteral("Shortcut.World2"), QStringLiteral("Ctrl+2; Ctrl+F2"));

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();
			view.applyShortcutPreferences();
			view.setAllTypingToCommandWindow(true);
			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			int       mapperCount = 0;
			int       worldCount  = 0;
			QShortcut mapper(QKeySequence(QStringLiteral("Ctrl+5")), &view);
			QShortcut worldTwo(QKeySequence(QStringLiteral("Ctrl+2")), &view);
			connect(&mapper, &QShortcut::activated, this, [&mapperCount] { ++mapperCount; });
			connect(&worldTwo, &QShortcut::activated, this, [&worldCount] { ++worldCount; });
			QSignalSpy                      sendSpy(&view, &WorldView::sendText);
			constexpr Qt::KeyboardModifiers ctrlKeypad = Qt::ControlModifier | Qt::KeypadModifier;

			// No entry: assigned shortcuts keep the key whether the keypad is on or off.
			for (const QString &enabled : {QStringLiteral("1"), QStringLiteral("0")})
			{
				setTestWorldAttribute(QStringLiteral("keypad_enable"), enabled);
				mapperCount = 0;
				QTest::keyClick(input, Qt::Key_5, ctrlKeypad);
				QTest::keyClick(input, Qt::Key_6, ctrlKeypad);
				QCOMPARE(mapperCount, 1);
				QCOMPARE(sendSpy.count(), 0);
				QVERIFY(input->toPlainText().isEmpty());
			}

			// A default kept alongside a custom key is still a default, so the keypad wins.
			setTestWorldAttribute(QStringLiteral("keypad_enable"), QStringLiteral("1"));
			QTest::keyClick(input, Qt::Key_2, ctrlKeypad);
			QCOMPARE(worldCount, 0);
			QCOMPARE(sendSpy.count(), 1);

			// The assigned shortcut also wins over a configured keypad entry; the plain key still sends its own.
			WorldRuntime::Keypad ctrlFive;
			ctrlFive.attributes.insert(QStringLiteral("name"), QStringLiteral("Ctrl+5"));
			ctrlFive.content = QStringLiteral("look");
			WorldRuntime::Keypad five;
			five.attributes.insert(QStringLiteral("name"), QStringLiteral("5"));
			five.content = QStringLiteral("score");
			runtime->setKeypadEntries({ctrlFive, five});
			mapperCount = 0;
			QTest::keyClick(input, Qt::Key_5, ctrlKeypad);
			QCOMPARE(mapperCount, 1);
			QCOMPARE(sendSpy.count(), 1);
			QTest::keyClick(input, Qt::Key_5, Qt::KeypadModifier);
			QCOMPARE(mapperCount, 1);
			QCOMPARE(sendSpy.count(), 2);
			QCOMPARE(sendSpy.at(1).at(0).toString(), QStringLiteral("score"));
		}

		void windowsAltNumpadAcceleratorDoesNotInsertCommittedCharacter()
		{
#ifndef Q_OS_WIN
			QSKIP("Windows-specific Alt+Numpad behavior");
#else
			resetTestState();

			{
				WorldRuntime *const runtime = runtimeForTest();
				WorldChildWindow    window(QStringLiteral("Accelerator"));
				window.setRuntime(runtime);
				WorldView &view = *window.view();
				view.resize(900, 640);
				view.show();
				view.setAllTypingToCommandWindow(true);
				QCoreApplication::processEvents();

				QPlainTextEdit *input = view.inputEditor();
				QVERIFY(input);
				input->setFocus(Qt::OtherFocusReason);
				QTRY_VERIFY(input->hasFocus());

				constexpr Qt::Key key             = Qt::Key_4;
				const QString     acceleratorText = QStringLiteral("accelerator-alt-numpad-ime");
				QVERIFY(registerOutputAccelerator(*runtime, key, Qt::AltModifier, true, acceleratorText) >=
				        0);

				QKeyEvent keyPress(QEvent::KeyPress, key, Qt::AltModifier, 0, 0x64, 0, QStringLiteral("4"),
				                   false, 1);
				QCoreApplication::sendEvent(input, &keyPress);
				QCoreApplication::processEvents();

				QCOMPARE(view.outputLines().count(acceleratorText), 1);

				QInputMethodEvent ime;
				ime.setCommitString(QStringLiteral("\u2666"));
				QCoreApplication::sendEvent(input, &ime);
				QCoreApplication::processEvents();

				QCOMPARE(input->toPlainText(), QString());
			}

			resetTestState();
#endif
		}

		void windowsAltNumpadAcceleratorDoesNotInsertFollowupPrintableKeyPress()
		{
#ifndef Q_OS_WIN
			QSKIP("Windows-specific Alt+Numpad behavior");
#else
			resetTestState();

			{
				WorldRuntime *const runtime = runtimeForTest();
				WorldChildWindow    window(QStringLiteral("Accelerator"));
				window.setRuntime(runtime);
				WorldView &view = *window.view();
				view.resize(900, 640);
				view.show();
				view.setAllTypingToCommandWindow(true);
				QCoreApplication::processEvents();

				QPlainTextEdit *input = view.inputEditor();
				QVERIFY(input);
				input->setFocus(Qt::OtherFocusReason);
				QTRY_VERIFY(input->hasFocus());

				constexpr Qt::Key key             = Qt::Key_4;
				const QString     acceleratorText = QStringLiteral("accelerator-alt-numpad-printable");
				QVERIFY(registerOutputAccelerator(*runtime, key, Qt::AltModifier, true, acceleratorText) >=
				        0);

				QKeyEvent acceleratorPress(QEvent::KeyPress, key, Qt::AltModifier, 0, 0x64, 0,
				                           QStringLiteral("4"), false, 1);
				QCoreApplication::sendEvent(input, &acceleratorPress);
				QCoreApplication::processEvents();

				QCOMPARE(view.outputLines().count(acceleratorText), 1);

				QKeyEvent followupPrintable(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, 0, 0, 0,
				                            QStringLiteral("\u2666"), false, 1);
				QCoreApplication::sendEvent(input, &followupPrintable);
				QCoreApplication::processEvents();

				QCOMPARE(input->toPlainText(), QString());
			}

			resetTestState();
#endif
		}

		void windowsAltNumpadAcceleratorDoesNotInsertFollowupPrintableKeyPressWithAltModifier()
		{
#ifndef Q_OS_WIN
			QSKIP("Windows-specific Alt+Numpad behavior");
#else
			resetTestState();

			{
				WorldRuntime *const runtime = runtimeForTest();
				WorldChildWindow    window(QStringLiteral("Accelerator"));
				window.setRuntime(runtime);
				WorldView &view = *window.view();
				view.resize(900, 640);
				view.show();
				view.setAllTypingToCommandWindow(true);
				QCoreApplication::processEvents();

				QPlainTextEdit *input = view.inputEditor();
				QVERIFY(input);
				input->setFocus(Qt::OtherFocusReason);
				QTRY_VERIFY(input->hasFocus());

				constexpr Qt::Key key             = Qt::Key_4;
				const QString     acceleratorText = QStringLiteral("accelerator-alt-numpad-alt-printable");
				QVERIFY(registerOutputAccelerator(*runtime, key, Qt::AltModifier, true, acceleratorText) >=
				        0);

				QKeyEvent acceleratorPress(QEvent::KeyPress, key, Qt::AltModifier, 0, 0x64, 0,
				                           QStringLiteral("4"), false, 1);
				QCoreApplication::sendEvent(input, &acceleratorPress);
				QCoreApplication::processEvents();

				QCOMPARE(view.outputLines().count(acceleratorText), 1);

				QKeyEvent followupPrintable(QEvent::KeyPress, Qt::Key_unknown, Qt::AltModifier, 0, 0, 0,
				                            QStringLiteral("\u2666"), false, 1);
				QCoreApplication::sendEvent(input, &followupPrintable);
				QCoreApplication::processEvents();

				QCOMPARE(input->toPlainText(), QString());
			}

			resetTestState();
#endif
		}

		void topRowDigitDoesNotTriggerNumpadAccelerator()
		{
			resetTestState();

			{
				WorldRuntime *const runtime = runtimeForTest();
				WorldChildWindow    window(QStringLiteral("Accelerator"));
				window.setRuntime(runtime);
				WorldView &view = *window.view();
				view.resize(900, 640);
				view.show();
				view.setAllTypingToCommandWindow(true);
				QCoreApplication::processEvents();

				QPlainTextEdit *input = view.inputEditor();
				QVERIFY(input);
				input->setFocus(Qt::OtherFocusReason);
				QTRY_VERIFY(input->hasFocus());

				constexpr Qt::Key key             = Qt::Key_8;
				const QString     acceleratorText = QStringLiteral("accelerator-numpad-8");
				QVERIFY(registerOutputAccelerator(*runtime, key, Qt::NoModifier, true, acceleratorText) >= 0);

				QTest::keyClick(input, key, Qt::NoModifier);
				QCoreApplication::processEvents();

				QCOMPARE(view.outputLines().count(acceleratorText), 0);
				QCOMPARE(input->toPlainText(), QStringLiteral("8"));
			}

			resetTestState();
		}

		void
		outputNavigationKeysFromInputUseSplitPagingAndCtrlShiftHomeEndWhenAllTypingToCommandWindowEnabled()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.setAllTypingToCommandWindow(true);
			QCoreApplication::processEvents();

			for (int i = 0; i < 320; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("input-key-scroll-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			int       shortcutTriggerCount = 0;
			QShortcut pageUpShortcut(QKeySequence(QStringLiteral("PageUp")), &view);
			QShortcut pageDownShortcut(QKeySequence(QStringLiteral("PageDown")), &view);
			for (QShortcut *shortcut : {&pageUpShortcut, &pageDownShortcut})
			{
				shortcut->setContext(Qt::ApplicationShortcut);
				connect(shortcut, &QShortcut::activated, this,
				        [&shortcutTriggerCount] { ++shortcutTriggerCount; });
			}

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());
			QVERIFY(!view.isScrollbackSplitActive());

			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QTest::keyClick(input, Qt::Key_PageUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());
			QCOMPARE(shortcutTriggerCount, 0);
			auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			QTRY_VERIFY(topBar->value() < topBar->maximum());

			topBar->setValue(topBar->minimum());
			QTest::keyClick(input, Qt::Key_PageDown);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());
			QCOMPARE(shortcutTriggerCount, 0);
			QTRY_VERIFY(topBar->value() > topBar->minimum());

			const int livePaneHeight = qMax(1, splitBottom->viewport()->height());
			QVERIFY(topBar->maximum() > livePaneHeight);
			const int splitMergeZoneValue =
			    qMax(topBar->minimum(), topBar->maximum() - qMax(1, livePaneHeight / 2));
			QVERIFY(splitMergeZoneValue < topBar->maximum());
			topBar->setValue(splitMergeZoneValue);
			QTest::keyClick(input, Qt::Key_PageDown);
			QCoreApplication::processEvents();
			QTRY_VERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(shortcutTriggerCount, 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			view.setInputText(QStringLiteral("home-end-input"), true);
			QCoreApplication::processEvents();
			QCOMPARE(input->textCursor().position(), 14);
			const int scrollBeforePlainHomeEnd = view.outputScrollPosition();

			QTest::keyClick(input, Qt::Key_End);
			QCoreApplication::processEvents();
			QCOMPARE(input->textCursor().position(), 14);
			QCOMPARE(view.outputScrollPosition(), scrollBeforePlainHomeEnd);

			QTest::keyClick(input, Qt::Key_Home);
			QCoreApplication::processEvents();
			QCOMPARE(input->textCursor().position(), 0);
			QCOMPARE(view.outputScrollPosition(), scrollBeforePlainHomeEnd);

			QTest::keyClick(input, Qt::Key_Home, Qt::ShiftModifier);
			QCoreApplication::processEvents();
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(view.outputScrollPosition(), scrollBeforePlainHomeEnd);

			QTest::keyClick(input, Qt::Key_Home, Qt::ControlModifier | Qt::ShiftModifier);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());
			std::tie(splitTop, splitBottom) = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			QTRY_COMPARE(topBar->value(), topBar->minimum());

			QTest::keyClick(input, Qt::Key_End, Qt::ShiftModifier);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());
			QTRY_COMPARE(topBar->value(), topBar->minimum());

			QTest::keyClick(input, Qt::Key_End, Qt::ControlModifier | Qt::ShiftModifier);
			QCoreApplication::processEvents();
			QTRY_VERIFY(!view.isScrollbackSplitActive());
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			resetTestState();
		}

		void outputNavigationKeysFromInputUseEffectiveShortcutOverrides()
		{
			resetTestState();
			AppController app;
			app.setGlobalOptionString(QStringLiteral("Shortcut.DisplayStart"), QStringLiteral("PgUp"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.setAllTypingToCommandWindow(true);
			view.applyShortcutPreferences();
			QCoreApplication::processEvents();

			for (int i = 0; i < 320; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("input-effective-shortcut-scroll-%1").arg(i), true);
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			int       shortcutTriggerCount = 0;
			QShortcut pageUpShortcut(QKeySequence(QStringLiteral("PageUp")), &view);
			pageUpShortcut.setContext(Qt::ApplicationShortcut);
			connect(&pageUpShortcut, &QShortcut::activated, this,
			        [&shortcutTriggerCount] { ++shortcutTriggerCount; });

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QTRY_VERIFY(bar->maximum() > bar->minimum());

			QCOMPARE(view.setOutputScroll(999999, true), 0);
			QTRY_COMPARE(view.outputScrollPosition(), bar->maximum());

			QTest::keyClick(input, Qt::Key_PageUp);
			QCoreApplication::processEvents();

			QCOMPARE(shortcutTriggerCount, 0);
			QTRY_VERIFY(view.isScrollbackSplitActive());
			auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			QTRY_COMPARE(topBar->value(), topBar->minimum());

			resetTestState();
		}

		void scrollbackSplitActivatesAndCollapsesWithAutoPause()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);

			for (int i = 0; i < 300; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-activate-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			QScrollBar *topBar = topBrowser->verticalScrollBar();
			QVERIFY(topBar);
			QTRY_VERIFY(topBar->maximum() > topBar->minimum());

			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			for (int i = 0; i < 6 && !view.isScrollbackSplitActive(); ++i)
			{
				QWheelEvent wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
				                    Qt::NoModifier, Qt::NoScrollPhase, false);
				QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
				QCoreApplication::processEvents();
			}
			QTRY_VERIFY(view.isScrollbackSplitActive());
			QTRY_VERIFY(outputSplitter->handleWidth() > 0);

			for (int i = 0; i < 80 && view.isScrollbackSplitActive(); ++i)
			{
				QWheelEvent wheelDown(localPos, globalPos, QPoint(0, 0), QPoint(0, -120), Qt::NoButton,
				                      Qt::NoModifier, Qt::NoScrollPhase, false);
				QCoreApplication::sendEvent(topBrowser->viewport(), &wheelDown);
				QCoreApplication::processEvents();
			}
			QTRY_VERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(outputSplitter->handleWidth(), 0);

			resetTestState();
		}

		/**
		 * @brief Verifies divider width bounds and inactive split-handle suppression.
		 */
		void splitViewDividerWidthAppliesOnlyWhileSplitIsActive()
		{
			resetTestState();

			WorldView  view;
			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QCOMPARE(outputSplitter->handleWidth(), 0);

			view.setSplitViewDividerWidth(12);
			QCOMPARE(outputSplitter->handleWidth(), 0);
			view.setScrollbackSplitActive(true);
			QCOMPARE(outputSplitter->handleWidth(), 12);

			view.setSplitViewDividerWidth(7);
			QCOMPARE(outputSplitter->handleWidth(), 7);
			view.setSplitViewDividerWidth(0);
			QCOMPARE(outputSplitter->handleWidth(), WorldView::kMinimumSplitViewDividerWidth);
			view.setSplitViewDividerWidth(201);
			QCOMPARE(outputSplitter->handleWidth(), WorldView::kMaximumSplitViewDividerWidth);

			view.setScrollbackSplitActive(false);
			QCOMPARE(outputSplitter->handleWidth(), 0);
			view.setSplitViewDividerWidth(12);
			QCOMPARE(outputSplitter->handleWidth(), 0);
			view.setScrollbackSplitActive(true);
			QCOMPARE(outputSplitter->handleWidth(), 12);

			resetTestState();
		}

		/**
		 * @brief Supplies thin and thick divider widths for exact native-canvas paint coverage.
		 */
		void splitViewDividerPaintFillsConfiguredHandle_data()
		{
			QTest::addColumn<int>("dividerWidth");

			QTest::newRow("one-pixel") << 1;
			QTest::newRow("two-pixels") << 2;
			QTest::newRow("three-pixels") << 3;
			QTest::newRow("thick") << 18;
		}

		/**
		 * @brief Verifies exact divider thickness and divider-only dirty-region repainting.
		 */
		void splitViewDividerPaintFillsConfiguredHandle()
		{
			QFETCH(int, dividerWidth);
			resetTestState();

			WorldView view;
			view.resize(760, 460);
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("divider-paint"), true);
			view.m_outputBackground = QColor(7, 19, 31);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *nativeCanvas = view.m_nativeOutputCanvas;
			QVERIFY(nativeCanvas);

			view.setScrollbackSplitActive(true);
			view.setSplitViewDividerWidth(dividerWidth);
			QCoreApplication::processEvents();

			QSplitterHandle *handle = outputSplitter->handle(1);
			QVERIFY(handle);
			const QRect handleRect(nativeCanvas->mapFromGlobal(handle->mapToGlobal(QPoint())),
			                       handle->size());
			const QRect visibleHandleRect = handleRect.intersected(nativeCanvas->rect());
			QVERIFY(visibleHandleRect.height() >= dividerWidth);
			QVERIFY(visibleHandleRect.width() > 0);

			QImage image(nativeCanvas->size(), QImage::Format_ARGB32_Premultiplied);
			image.fill(Qt::transparent);
			{
				QPainter painter(&image);
				nativeCanvas->render(&painter);
			}
			const int    sampleX       = visibleHandleRect.center().x();
			const QColor dividerColour = image.pixelColor(sampleX, visibleHandleRect.center().y());
			QVERIFY(dividerColour.alpha() > 0);
			QVERIFY(dividerColour != view.m_outputBackground);
			int paintedDividerRows = 0;
			int firstPaintedRow    = -1;
			int lastPaintedRow     = -1;
			for (int y = visibleHandleRect.top(); y <= visibleHandleRect.bottom(); ++y)
			{
				if (image.pixelColor(sampleX, y) != dividerColour)
					continue;
				if (firstPaintedRow < 0)
					firstPaintedRow = y;
				lastPaintedRow = y;
				++paintedDividerRows;
			}
			QCOMPARE(paintedDividerRows, dividerWidth);
			QVERIFY(firstPaintedRow >= visibleHandleRect.top());
			QVERIFY(lastPaintedRow <= visibleHandleRect.bottom());
			const int topGap    = firstPaintedRow - visibleHandleRect.top();
			const int bottomGap = visibleHandleRect.bottom() - lastPaintedRow;
			QVERIFY(qAbs(topGap - bottomGap) <= 1);

			const QRect dividerOnlyDirtyRect(visibleHandleRect.left(), firstPaintedRow,
			                                 visibleHandleRect.width(), paintedDividerRows);
			QImage      dividerOnlyImage(nativeCanvas->size(), QImage::Format_ARGB32_Premultiplied);
			dividerOnlyImage.fill(view.m_outputBackground);
			{
				QPainter painter(&dividerOnlyImage);
				view.paintNativeOutputCanvas(&painter, QRegion(dividerOnlyDirtyRect));
			}
			QCOMPARE(dividerOnlyImage.pixelColor(sampleX, dividerOnlyDirtyRect.center().y()), dividerColour);

			resetTestState();
		}

		void escapeAlwaysCollapsesSplit_data()
		{
			QTest::addColumn<bool>("escapeDeletesInput");

			QTest::newRow("escape-deletes-input-disabled") << false;
			QTest::newRow("escape-deletes-input-enabled") << true;
		}

		void escapeAlwaysCollapsesSplit()
		{
			QFETCH(bool, escapeDeletesInput);
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("escape_deletes_input"),
			                      escapeDeletesInput ? QStringLiteral("1") : QStringLiteral("0"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 300; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-escape-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			QScrollBar *topBar = topBrowser->verticalScrollBar();
			QVERIFY(topBar);
			QTRY_VERIFY(topBar->maximum() > topBar->minimum());

			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			view.setInputText(QStringLiteral("escape-collapse-input"), true);
			input->setFocus();
			QTest::keyClick(input, Qt::Key_Escape);
			QCoreApplication::processEvents();

			QTRY_VERIFY(!view.isScrollbackSplitActive());
			resetTestState();
		}

		void scrollbackSplitLivePaneSticksToBottomOnAppend()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 260; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-live-stick-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			QScrollBar *topBar = topBrowser->verticalScrollBar();
			QVERIFY(topBar);
			QTRY_VERIFY(topBar->maximum() > topBar->minimum());

			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *splitTopBar = splitTop->verticalScrollBar();
			QVERIFY(splitTopBar);
			QScrollBar *liveBar = splitBottom->verticalScrollBar();
			QVERIFY(liveBar);
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());
			const int topBeforeAppend = splitTopBar->value();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-live-stick-new"), true);
			QCoreApplication::processEvents();
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());
			QCOMPARE(splitTopBar->value(), topBeforeAppend);

			resetTestState();
		}

		void scrollbackSplitTopPaneStaysAnchoredDuringHeadTrimAppends()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("220"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-anchor-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *liveBar = splitBottom->verticalScrollBar();
			QVERIFY(liveBar);
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			auto selectWordInView = [&view](const QTextBrowser *target, const QVector<QPoint> &points)
			{
				for (const QPoint &point : points)
				{
					QTest::mouseDClick(target->viewport(), Qt::LeftButton, Qt::NoModifier, point);
					QCoreApplication::processEvents();
					if (view.hasOutputSelection() && !view.outputSelectionText().isEmpty())
						return view.outputSelectionText();
				}
				return QString{};
			};

			const QVector<QPoint> topProbePoints{
			    splitTop->viewport()->rect().center(),
			    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 3)),
			    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 2)),
			};
			const QString beforeAnchorWord = selectWordInView(splitTop, topProbePoints);
			QVERIFY(beforeAnchorWord.startsWith(QStringLiteral("split-anchor-")));

			for (int i = 0; i < 40; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-anchor-tail-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			const QString afterAnchorWord = selectWordInView(splitTop, topProbePoints);
			QCOMPARE(afterAnchorWord, beforeAnchorWord);

			resetTestState();
		}

		void scrollbackSplitTopPanePreservesWrappedAnchorDuringVariableHeadTrimAppends()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("220"));
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));

			WorldView view;
			view.resize(540, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 60; ++i)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-variable-trim-%1 ").arg(i) +
				                                                QStringLiteral("wide text ").repeated(48),
				                                            true);
			}
			for (int i = 0; i < 160; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-variable-anchor-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			QScrollBar *liveBar = splitBottom->verticalScrollBar();
			QVERIFY(liveBar);
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			auto selectWordInView = [&view](const QTextBrowser *target, const QVector<QPoint> &points)
			{
				for (const QPoint &point : points)
				{
					QTest::mouseDClick(target->viewport(), Qt::LeftButton, Qt::NoModifier, point);
					QCoreApplication::processEvents();
					if (view.hasOutputSelection() && !view.outputSelectionText().isEmpty())
						return view.outputSelectionText();
				}
				return QString{};
			};

			const QVector<QPoint> topProbePoints{
			    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 4)),
			    splitTop->viewport()->rect().center(),
			    QPoint(24, qMax(8, (splitTop->viewport()->rect().height() * 3) / 4)),
			};
			QString beforeAnchorWord;
			for (int attempt = 0; attempt <= 12 && beforeAnchorWord.isEmpty(); ++attempt)
			{
				const int targetValue =
				    topBar->minimum() + ((topBar->maximum() - topBar->minimum()) * attempt) / 12;
				topBar->setValue(targetValue);
				QCoreApplication::processEvents();
				const QString candidate = selectWordInView(splitTop, topProbePoints);
				if (candidate.startsWith(QStringLiteral("split-variable-anchor-")))
					beforeAnchorWord = candidate;
			}
			QVERIFY(beforeAnchorWord.startsWith(QStringLiteral("split-variable-anchor-")));

			WorldRuntime *const runtime         = runtimeForTest();
			const qint64        firstLineNumber = runtime->lines().constFirst().lineNumber;
			runtime->beginOutputViewMutationBatch();
			const bool insertionApplied = runtime->writeLuaCallbackOutputAtLineAnchor(
			    firstLineNumber, 1, 1, false, QStringLiteral("split wrapped insertion ").repeated(40),
			    WorldRuntime::LineNote, {}, true);
			runtime->endOutputViewMutationBatch();
			QVERIFY(insertionApplied);
			QCoreApplication::processEvents();
			const QString afterInsertionAnchorWord = selectWordInView(splitTop, topProbePoints);
			QCOMPARE(afterInsertionAnchorWord, beforeAnchorWord);

			for (int i = 0; i < 60; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-variable-tail-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			const QString afterAnchorWord = selectWordInView(splitTop, topProbePoints);
			QCOMPARE(afterAnchorWord, beforeAnchorWord);

			resetTestState();
		}

		void scrollbackSplitTopPaneStaysAnchoredDuringCappedPluginPromptCycles()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("80"));

			WorldView view;
			view.resize(540, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 80; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-plugin-anchor-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *liveBar = splitBottom->verticalScrollBar();
			QVERIFY(liveBar);

			auto selectAnchorWord = [&view, splitTop]()
			{
				const QVector<QPoint> points{
				    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 4)),
				    splitTop->viewport()->rect().center(),
				    QPoint(24, qMax(8, (splitTop->viewport()->rect().height() * 3) / 4)),
				};
				for (const QPoint &point : points)
				{
					QTest::mouseDClick(splitTop->viewport(), Qt::LeftButton, Qt::NoModifier, point);
					QCoreApplication::processEvents();
					if (view.outputSelectionText().startsWith(QStringLiteral("split-plugin-anchor-")))
						return view.outputSelectionText();
				}
				return QString{};
			};

			QString     beforeAnchorWord;
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			topBar->setValue(topBar->maximum());
			QCoreApplication::processEvents();
			beforeAnchorWord = selectAnchorWord();
			QVERIFY(beforeAnchorWord.startsWith(QStringLiteral("split-plugin-anchor-")));

			for (int cycle = 0; cycle < 8; ++cycle)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-plugin-room-%1").arg(cycle),
				                                            true);
				view.updatePartialOutputText(QStringLiteral("<split-plugin-prompt-%1> ").arg(cycle));
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("A"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(" <---("), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("B"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(")---> "), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("C"), true);
				view.updatePartialOutputText(QStringLiteral("<split-plugin-prompt-%1> ").arg(cycle));
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("<split-plugin-prompt-%1> look").arg(cycle), true);
				QCoreApplication::processEvents();
			}
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			const QString afterAnchorWord = selectAnchorWord();
			QCOMPARE(afterAnchorWord, beforeAnchorWord);
			resetTestState();
		}

		void selectionPersistsDuringCappedPluginPromptCycles()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("80"));

			WorldView view;
			view.resize(540, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 80; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("select-plugin-anchor-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QVERIFY(lines.size() >= 68);
			constexpr int  selectedLineIndex = 64;
			const QString &selectedText      = lines.at(selectedLineIndex);
			view.selectOutputRange(selectedLineIndex, 0, sizeToInt(selectedText.size()));
			QTRY_COMPARE(view.outputSelectionText(), selectedText);

			for (int cycle = 0; cycle < 6; ++cycle)
			{
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("select-plugin-room-%1").arg(cycle), true);
				view.updatePartialOutputText(QStringLiteral("<select-plugin-prompt-%1> ").arg(cycle));
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("A"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(" <---("), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("B"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(")---> "), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("C"), true);
				view.updatePartialOutputText(QStringLiteral("<select-plugin-prompt-%1> ").arg(cycle));
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("<select-plugin-prompt-%1> look").arg(cycle), true);
				QCoreApplication::processEvents();
			}

			QTRY_VERIFY(view.hasOutputSelection());
			QTRY_COMPARE(view.outputSelectionText(), selectedText);
			QVERIFY(view.outputLines().contains(selectedText));
			resetTestState();
		}

		void splitTopSelectionPersistsDuringCappedPluginPromptCycles()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("80"));

			WorldView view;
			view.resize(540, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 80; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("split-select-plugin-anchor-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);
			topBar->setValue(topBar->maximum());
			QCoreApplication::processEvents();

			const QVector<QPoint> points{
			    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 4)),
			    splitTop->viewport()->rect().center(),
			    QPoint(24, qMax(8, (splitTop->viewport()->rect().height() * 3) / 4)),
			};
			QString selectedText;
			for (const QPoint &point : points)
			{
				QTest::mouseDClick(splitTop->viewport(), Qt::LeftButton, Qt::NoModifier, point);
				QCoreApplication::processEvents();
				if (view.outputSelectionText().startsWith(QStringLiteral("split-select-plugin-anchor-")))
				{
					selectedText = view.outputSelectionText();
					break;
				}
			}
			QVERIFY(selectedText.startsWith(QStringLiteral("split-select-plugin-anchor-")));

			for (int cycle = 0; cycle < 6; ++cycle)
			{
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("split-select-plugin-room-%1").arg(cycle), true);
				view.updatePartialOutputText(QStringLiteral("<split-select-plugin-prompt-%1> ").arg(cycle));
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("A"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(" <---("), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("B"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(")---> "), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("C"), true);
				view.updatePartialOutputText(QStringLiteral("<split-select-plugin-prompt-%1> ").arg(cycle));
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("<split-select-plugin-prompt-%1> look").arg(cycle), true);
				QCoreApplication::processEvents();
			}

			QTRY_VERIFY(view.hasOutputSelection());
			QTRY_COMPARE(view.outputSelectionText(), selectedText);
			resetTestState();
		}

		void scrollbackSplitKeepsLivePaneRatioOnResize()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldView view;
			view.resize(760, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);

			for (int i = 0; i < 260; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-resize-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			QList<int> beforeSizes = outputSplitter->sizes();
			QVERIFY(beforeSizes.size() >= 2);
			const int beforeTotal = beforeSizes.at(0) + beforeSizes.at(1);
			QVERIFY(beforeTotal > 0);
			const int beforeRatio = static_cast<int>(
			    (static_cast<qint64>(beforeSizes.at(1)) * QMudSplitView::kRatioScale + beforeTotal / 2) /
			    beforeTotal);

			view.resize(900, 620);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const QList<int> afterSizes = outputSplitter->sizes();
			QVERIFY(afterSizes.size() >= 2);
			const int afterTotal = afterSizes.at(0) + afterSizes.at(1);
			QVERIFY(afterTotal > 0);
			const int afterRatio = static_cast<int>(
			    (static_cast<qint64>(afterSizes.at(1)) * QMudSplitView::kRatioScale + afterTotal / 2) /
			    afterTotal);
			QVERIFY(qAbs(afterRatio - beforeRatio) <= 25);

			resetTestState();
		}

		void scrollbackSplitRatioPersistsInWorldAcrossEntryPaths()
		{
			resetTestState();
			WorldRuntime *const runtime = runtimeForTest();
			runtime->setWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			runtime->setWorldAttribute(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName),
			                           QStringLiteral("4000"));

			WorldView view;
			view.resize(760, 520);
			view.show();
			setTestRuntime(view, runtime);
			view.setAllTypingToCommandWindow(true);
			QCoreApplication::processEvents();

			for (int i = 0; i < 260; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-ratio-%1").arg(i), true);
			QCoreApplication::processEvents();

			QPlainTextEdit *const input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());
			QTest::keyClick(input, Qt::Key_PageUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			QSplitter *const splitter = findOutputSplitter(view);
			QVERIFY(splitter);
			auto livePaneRatio = [splitter]
			{
				const QList<int> sizes = splitter->sizes();
				if (sizes.size() < 2)
					return 0;
				const int total = sizes.at(0) + sizes.at(1);
				if (total <= 0)
					return 0;
				return static_cast<int>(
				    (static_cast<qint64>(sizes.at(1)) * QMudSplitView::kRatioScale + total / 2) / total);
			};
			QTRY_VERIFY(qAbs(livePaneRatio() - 4000) <= 25);

			view.resize(900, 700);
			QCoreApplication::processEvents();
			view.setScrollbackSplitActive(false);
			QCOMPARE(
			    runtime->worldAttributeValue(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName)),
			    QStringLiteral("4000"));

			QTextBrowser *const output = findVisibleOutputBrowser(view);
			QVERIFY(output);
			QCOMPARE(view.setOutputScroll(999999, true), 0);
			const QPointF localPos(output->viewport()->rect().center());
			const QPointF globalPos(output->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
			                      Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(output->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());
			QTRY_VERIFY(qAbs(livePaneRatio() - 4000) <= 25);

			splitter->setOpaqueResize(true);
			QSplitterHandle *const handle = splitter->handle(1);
			QVERIFY(handle);
			const QPoint pressPosition = handle->rect().center();
			QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, pressPosition);
			const QPoint dragPosition = pressPosition + QPoint(0, 70);
			const QPoint dragGlobal   = handle->mapToGlobal(dragPosition);
			QMouseEvent  dragEvent(QEvent::MouseMove, QPointF(dragPosition), QPointF(dragPosition),
			                       QPointF(dragGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(handle, &dragEvent);
			QCoreApplication::processEvents();
			const int draggedRatio = livePaneRatio();
			QVERIFY(qAbs(draggedRatio - 4000) > 100);
			QCOMPARE(
			    runtime->worldAttributeValue(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName)),
			    QStringLiteral("4000"));

			runtime->setBackgroundColour(qRgb(17, 29, 43));
			QCoreApplication::processEvents();
			QVERIFY(qAbs(livePaneRatio() - draggedRatio) <= 25);
			QCOMPARE(
			    runtime->worldAttributeValue(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName)),
			    QStringLiteral("4000"));

			const QPoint releasePosition = handle->mapFromGlobal(dragGlobal);
			QMouseEvent  releaseEvent(QEvent::MouseButtonRelease, QPointF(releasePosition),
			                          QPointF(releasePosition), QPointF(dragGlobal), Qt::LeftButton,
			                          Qt::NoButton, Qt::NoModifier);
			QCoreApplication::sendEvent(handle, &releaseEvent);
			QCoreApplication::processEvents();
			bool      persistedOk = false;
			const int persistedRatio =
			    runtime->worldAttributeValue(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName))
			        .toInt(&persistedOk);
			QVERIFY(persistedOk);
			QVERIFY(qAbs(persistedRatio - draggedRatio) <= 25);

			view.setScrollbackSplitActive(false);
			view.setScrollbackSplitActive(true);
			QTRY_VERIFY(qAbs(livePaneRatio() - persistedRatio) <= 25);

			QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, handle->rect().center());
			const QPoint overrideDragPosition = handle->rect().center() - QPoint(0, 45);
			const QPoint overrideDragGlobal   = handle->mapToGlobal(overrideDragPosition);
			QMouseEvent  overrideDragEvent(QEvent::MouseMove, QPointF(overrideDragPosition),
			                               QPointF(overrideDragPosition), QPointF(overrideDragGlobal),
			                               Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(handle, &overrideDragEvent);
			QCoreApplication::processEvents();
			QVERIFY(qAbs(livePaneRatio() - persistedRatio) > 100);

			const WorldNumericOption *const ratioOption = QMudWorldOptions::findWorldNumericOption(
			    QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName));
			QVERIFY(ratioOption);
			QCOMPARE(runtime->setOptionItem(*ratioOption, 3000), eOK);
			QCoreApplication::processEvents();
			QTRY_VERIFY(qAbs(livePaneRatio() - 3000) <= 25);
			QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, handle->rect().center());
			QCoreApplication::processEvents();
			QCOMPARE(
			    runtime->worldAttributeValue(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName)),
			    QStringLiteral("3000"));

			view.resize(760, 480);
			QCoreApplication::processEvents();
			QTRY_VERIFY(qAbs(livePaneRatio() - 3000) <= 25);

			splitter->setSizes(QList<int>() << 1 << 0);
			emit splitter->splitterMoved(splitter->height(), 1);
			QCoreApplication::processEvents();
			QCOMPARE(livePaneRatio(), 0);
			QMouseEvent collapsedReleaseEvent(QEvent::MouseButtonRelease, QPointF(), QPointF(), QPointF(),
			                                  Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			QCoreApplication::sendEvent(handle, &collapsedReleaseEvent);
			QCoreApplication::processEvents();
			QCOMPARE(
			    runtime->worldAttributeValue(QString::fromLatin1(QMudSplitView::kLivePaneRatioOptionName)),
			    QStringLiteral("0"));

			view.setScrollbackSplitActive(false);
			view.setScrollbackSplitActive(true);
			QTRY_COMPARE(livePaneRatio(), 0);

			resetTestState();
		}

		void scrollCommandsTargetTopPaneAndCollapseAtEndWhenSplitActive()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 260; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-scroll-cmd-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar  = splitTop->verticalScrollBar();
			QScrollBar *liveBar = splitBottom->verticalScrollBar();
			QVERIFY(topBar);
			QVERIFY(liveBar);

			const int liveBefore = liveBar->value();
			view.scrollOutputToStart();
			QTRY_COMPARE(topBar->value(), topBar->minimum());
			QCOMPARE(liveBar->value(), liveBefore);

			view.scrollOutputLineDown();
			QTRY_VERIFY(topBar->value() > topBar->minimum());
			QCOMPARE(liveBar->value(), liveBefore);

			const int topBeforePageDown = topBar->value();
			view.scrollOutputPageDown();
			QTRY_VERIFY(topBar->value() > topBeforePageDown);
			QCOMPARE(liveBar->value(), liveBefore);

			topBar->setValue(topBar->maximum());
			view.scrollOutputPageDown();
			QTRY_VERIFY(!view.isScrollbackSplitActive());
			QTRY_COMPARE(view.outputScrollPosition(), topBar->maximum());

			resetTestState();
		}

		/**
		 * @brief Verifies a sub-notch wheel event does not synchronously drain pending incoming output.
		 */
		void subNotchWheelDoesNotDrainPendingIncomingPresentation()
		{
			resetTestState();

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			for (int index = 0; index < 120; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("sub-notch-primer-%1").arg(index),
				                                            true);
			}
			QCoreApplication::processEvents();

			QTextBrowser *const browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QTRY_VERIFY(browser->verticalScrollBar()->maximum() > 0);
			const quint64 presentedRevision = view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("sub-notch-pending"), true);
			QVERIFY(view.m_nativeRuntimeOutputPresentationQueued);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, presentedRevision);

			const QPointF localPos(browser->viewport()->rect().center());
			const QPointF globalPos(browser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   partialWheel(localPos, globalPos, QPoint(), QPoint(0, 60), Qt::NoButton,
			                           Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(browser->viewport(), &partialWheel);

			QVERIFY(view.m_nativeRuntimeOutputPresentationQueued);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, presentedRevision);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision > presentedRevision);

			resetTestState();
		}

		void splitSelectionAndCopyFollowLastSelectedPane()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("unique_top_token"), true);
			for (int i = 0; i < 240; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-select-fill-%1").arg(i),
				                                            true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("unique_live_token"), true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			auto selectWordInView = [&view](const QTextBrowser *target, const QVector<QPoint> &points)
			{
				for (const QPoint &point : points)
				{
					QTest::mouseDClick(target->viewport(), Qt::LeftButton, Qt::NoModifier, point);
					QCoreApplication::processEvents();
					if (view.hasOutputSelection() && !view.outputSelectionText().isEmpty())
						return view.outputSelectionText();
				}
				return QString{};
			};

			const QVector<QPoint> topProbePoints{
			    splitTop->viewport()->rect().center(),
			    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 3)),
			    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 2)),
			};
			const QVector<QPoint> bottomProbePoints{
			    QPoint(24, qMax(8, splitBottom->viewport()->rect().height() / 2)),
			    QPoint(24, qMax(8, splitBottom->viewport()->rect().height() - 12)),
			    splitBottom->viewport()->rect().center(),
			};
			const QString topSelection  = selectWordInView(splitTop, topProbePoints);
			const QString liveSelection = selectWordInView(splitBottom, bottomProbePoints);
			QVERIFY(!topSelection.isEmpty());
			QVERIFY(!liveSelection.isEmpty());

			view.copySelection();
			QTRY_COMPARE(QGuiApplication::clipboard()->text(), liveSelection);

			view.copySelectionAsHtml();
			const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
			QVERIFY(mime);
			QVERIFY(mime->hasHtml());
			QCOMPARE(mime->text(), mime->html());
			QVERIFY(mime->text().contains(QStringLiteral("<!-- Produced by QMud")));
			QVERIFY(mime->html().contains(liveSelection));

			const QString topSelectionAgain = selectWordInView(splitTop, topProbePoints);
			QVERIFY(!topSelectionAgain.isEmpty());
			view.copySelection();
			QTRY_COMPARE(QGuiApplication::clipboard()->text(), topSelectionAgain);
			resetTestState();
		}

		/**
		 * @brief Covers both directions and speed limits for interactive and observer output.
		 */
		void nativeSelectionAutoScrollMovesOncePerTick_data()
		{
			QTest::addColumn<int>("distance");
			QTest::addColumn<bool>("observer");
			QTest::addColumn<int>("selectionChanges");
			QTest::newRow("up-one") << -1 << false << 1;
			QTest::newRow("up-ten") << -240 << false << 1;
			QTest::newRow("down-one") << 1 << false << 1;
			QTest::newRow("down-ten-past-live-tail") << 240 << false << 1;
			QTest::newRow("observer") << -240 << true << 1;
		}

		/**
		 * @brief Checks scrolling, stable anchors, selection publication and final review speech per tick.
		 */
		void nativeSelectionAutoScrollMovesOncePerTick()
		{
			QFETCH(int, distance);
			QFETCH(bool, observer);
			QFETCH(int, selectionChanges);
			resetTestState();
			const ScopedTestStateReset cleanup;
			setTestQtAccessibilitySpeechEnabled(true);
			qmudInstallWorldOutputAccessibility();
			WorldView view;
			QVERIFY(prepareSelectionScrollView(view, observer));
			const auto [top, live] = findSplitOutputBrowsers(view);
			QVERIFY(top);
			QVERIFY(live);
			QWidget *const viewport        = top->viewport();
			const QPoint   originalPointer = QCursor::pos();
			const auto     release         = qScopeGuard(
			    [viewport, originalPointer]
			    {
				    QTest::mouseRelease(viewport, Qt::LeftButton);
				    QCursor::setPos(originalPointer);
			    });
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
			const QPoint outside = viewport->mapToGlobal(
			    QPoint(20, distance < 0 ? distance : viewport->height() - 1 + distance));
			moveSelectionScrollPointer(*top, outside);
			QVERIFY(view.m_selectionAutoScrollTimer->isActive());
			const auto     anchor     = view.m_nativeOutputSelection.anchor;
			const int      before     = view.outputScrollPosition();
			const int      liveBefore = live->verticalScrollBar()->value();
			const int      count      = qMin(10, 1 + qAbs(distance) / 20);
			const int      delta      = count * view.outputScrollUnitsPerLine() * (distance < 0 ? -1 : 1);
			QSignalSpy     scrolls(&view, &WorldView::outputScrollChanged);
			QSignalSpy     selections(&view, &WorldView::outputSelectionChanged);
			QWidget *const canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QVERIFY(QAccessible::queryAccessibleInterface(canvas));
			ScopedAccessibleUpdateCapture capture;
			view.nativeOutputSelectionAutoScrollTick();
			QCOMPARE(view.outputScrollPosition(), before + delta);
			QCOMPARE(scrolls.count(), 1);
			QCOMPARE(selections.count(), selectionChanges);
			QCOMPARE(view.m_nativeOutputSelection.anchor.line, anchor.line);
			QCOMPARE(view.m_nativeOutputSelection.anchor.column, anchor.column);
			QVERIFY(view.m_nativeOutputSelection.dragging);
			QVERIFY(view.hasOutputSelection());
			QCOMPARE(live->verticalScrollBar()->value(), liveBefore);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), observer ? 0 : 1);
			if (observer)
			{
				QVERIFY(!view.m_drawNotifyQueued);
				QVERIFY(!view.m_drawViewportNotificationPending);
			}
		}

		/**
		 * @brief Checks split activation and collapse while retaining one drag and its anchor.
		 */
		void nativeSelectionAutoScrollCrossesSplitTransitions()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareSelectionScrollView(view));
			view.scrollOutputToEnd();
			QCoreApplication::processEvents();
			QVERIFY(!view.isScrollbackSplitActive());
			const auto [top, live] = findSplitOutputBrowsers(view);
			QVERIFY(top);
			QVERIFY(live);
			QWidget *const viewport = top->viewport();
			const auto release = qScopeGuard([viewport] { QTest::mouseRelease(viewport, Qt::LeftButton); });
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
			moveSelectionScrollPointer(*top, viewport->mapToGlobal(QPoint(20, -30)));
			const auto anchor = view.m_nativeOutputSelection.anchor;
			view.nativeOutputSelectionAutoScrollTick();
			QVERIFY(view.isScrollbackSplitActive());
			WorldView::NativeOutputPosition expected;
			QVERIFY(view.nativeOutputHitTest(view.m_output, QPoint(20, 0), expected));
			QCOMPARE(view.m_nativeOutputSelection.cursor.line, expected.line);
			QCOMPARE(view.m_nativeOutputSelection.cursor.column, expected.column);
			QCOMPARE(live->verticalScrollBar()->value(), live->verticalScrollBar()->maximum());
			const auto state = view.nativeOutputScrollState(view.m_output);
			const int  seam  = view.nativeSplitTopScrollSeamValue(state.maximum);
			QVERIFY(view.setSemanticOutputScrollPosition(top->verticalScrollBar(),
			                                             seam - view.outputScrollUnitsPerLine()));
			const QPoint collapsePointer = live->viewport()->mapToGlobal(live->viewport()->rect().center());
			moveSelectionScrollPointer(*top, collapsePointer);
			QVERIFY(view.m_selectionAutoScrollTimer->isActive());
			view.nativeOutputSelectionAutoScrollTick();
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(view.outputScrollPosition(), top->verticalScrollBar()->maximum());
			QCOMPARE(view.m_nativeOutputSelection.anchor.line, anchor.line);
			QCOMPARE(view.m_nativeOutputSelection.anchor.column, anchor.column);
			QVERIFY(view.m_nativeOutputSelection.dragging);
			QVERIFY(view.hasOutputSelection());
			QVERIFY(!view.m_selectionAutoScrollTimer->isActive());
			QVERIFY(
			    view.nativeOutputHitTest(view.m_output, viewport->mapFromGlobal(collapsePointer), expected));
			QCOMPARE(view.m_nativeOutputSelection.cursor.line, expected.line);
			QCOMPARE(view.m_nativeOutputSelection.cursor.column, expected.column);
			QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(90, 30));
			QVERIFY(view.nativeOutputHitTest(view.m_output, QPoint(90, 30), expected));
			QCOMPARE(view.m_nativeOutputSelection.cursor.line, expected.line);
			QCOMPARE(view.m_nativeOutputSelection.cursor.column, expected.column);
			QVERIFY(!view.m_nativeOutputSelection.dragging);
		}

		/**
		 * @brief Covers stopping edge scrolling with and without ending or clearing the selection.
		 */
		void nativeSelectionAutoScrollStops_data()
		{
			QTest::addColumn<QString>("action");
			for (const QString &action :
			     {QStringLiteral("inside"), QStringLiteral("release"), QStringLiteral("lost-button"),
			      QStringLiteral("clear"), QStringLiteral("hide"), QStringLiteral("unexposed"),
			      QStringLiteral("minimize"), QStringLiteral("presentation")})
				QTest::newRow(qPrintable(action)) << action;
		}

		/**
		 * @brief Checks that cancellation does not scroll or discard a completed selection.
		 */
		void nativeSelectionAutoScrollStops()
		{
			QFETCH(QString, action);
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareSelectionScrollView(view));
			QTextBrowser *const top = findSplitOutputBrowsers(view).first;
			QVERIFY(top);
			QWidget *const viewport = top->viewport();
			const auto release = qScopeGuard([viewport] { QTest::mouseRelease(viewport, Qt::LeftButton); });
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
			moveSelectionScrollPointer(*top, viewport->mapToGlobal(QPoint(20, -60)));
			QVERIFY(view.m_selectionAutoScrollTimer->isActive());
			const QString selected = view.outputSelectionText();
			QVERIFY(!selected.isEmpty());
			if (action == QStringLiteral("inside"))
				moveSelectionScrollPointer(*top, viewport->mapToGlobal(viewport->rect().center()));
			else if (action == QStringLiteral("release"))
				QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(20, -60));
			else if (action == QStringLiteral("lost-button"))
			{
				constexpr QPoint local(20, -60);
				QMouseEvent lost(QEvent::MouseMove, QPointF(local), QPointF(viewport->mapToGlobal(local)),
				                 Qt::NoButton, Qt::NoButton, Qt::NoModifier);
				QCoreApplication::sendEvent(viewport, &lost);
			}
			else if (action == QStringLiteral("clear"))
				view.clearNativeOutputSelection();
			else if (action == QStringLiteral("hide"))
				view.hide();
			else if (action == QStringLiteral("unexposed"))
				view.windowHandle()->hide();
			else if (action == QStringLiteral("minimize"))
				view.showMinimized();
			else
				view.setOutputPresentationExposed(false);
			const int before = view.outputScrollPosition();
			view.nativeOutputSelectionAutoScrollTick();
			QCOMPARE(view.outputScrollPosition(), before);
			QVERIFY(!view.m_selectionAutoScrollTimer->isActive());
			QCOMPARE(view.m_nativeOutputSelection.dragging, action == QStringLiteral("inside"));
			if (action != QStringLiteral("clear") && action != QStringLiteral("inside"))
				QCOMPARE(view.outputSelectionText(), selected);
			view.showNormal();
			view.setOutputPresentationExposed(true);
			const int restored = view.outputScrollPosition();
			view.nativeOutputSelectionAutoScrollTick();
			QCOMPARE(view.outputScrollPosition(), restored);
			QVERIFY(!view.m_selectionAutoScrollTimer->isActive());
		}

		/**
		 * @brief Keeps live-pane drags from starting primary-pane auto-scroll.
		 */
		void nativeSelectionAutoScrollIgnoresLivePaneOrigin()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareSelectionScrollView(view));
			const auto [top, live] = findSplitOutputBrowsers(view);
			QVERIFY(top);
			QVERIFY(live);
			QVERIFY(view.isScrollbackSplitActive());
			QWidget *const viewport = live->viewport();
			const auto release = qScopeGuard([viewport] { QTest::mouseRelease(viewport, Qt::LeftButton); });
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
			moveSelectionScrollPointer(*live, top->viewport()->mapToGlobal(QPoint(20, -80)));
			const int before = view.outputScrollPosition();
			view.nativeOutputSelectionAutoScrollTick();
			QCOMPARE(view.outputScrollPosition(), before);
			QVERIFY(!view.m_selectionAutoScrollTimer->isActive());
			QVERIFY(view.m_nativeOutputSelection.dragging);
			QVERIFY(view.hasOutputSelection());
			QCOMPARE(live->verticalScrollBar()->value(), live->verticalScrollBar()->maximum());
		}

		/**
		 * @brief Preserves the backing source anchor when incoming output trims older lines during a drag.
		 */
		void nativeSelectionAutoScrollRemapsIncomingHeadTrim()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("300"));
			WorldView view;
			QVERIFY(prepareSelectionScrollView(view));
			QTextBrowser *const top = findSplitOutputBrowsers(view).first;
			QVERIFY(top);
			QWidget *const viewport = top->viewport();
			const auto release = qScopeGuard([viewport] { QTest::mouseRelease(viewport, Qt::LeftButton); });
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
			moveSelectionScrollPointer(*top, viewport->mapToGlobal(QPoint(20, -30)));
			const qint64 anchorLine = view.m_nativeOutputSelection.anchorIdentity.firstRuntimeLineNumber;
			QVERIFY(anchorLine > 0);
			const int anchorColumn = view.m_nativeOutputSelection.anchor.column;
			for (int i = 0; i < 10; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("incoming-scroll-%1").arg(i),
				                                            true);
			view.nativeOutputSelectionAutoScrollTick();
			QVERIFY(view.m_nativeOutputSelection.dragging);
			QVERIFY(view.hasOutputSelection());
			QCOMPARE(view.m_nativeOutputSelection.anchorIdentity.firstRuntimeLineNumber, anchorLine);
			QCOMPARE(view.m_nativeOutputSelection.anchor.column, anchorColumn);
			QCOMPARE(runtimeForTest()->lines().size(), 300);
			QTextBrowser *const live = findSplitOutputBrowsers(view).second;
			QVERIFY(live);
			QCOMPARE(live->verticalScrollBar()->value(), live->verticalScrollBar()->maximum());
		}

		/**
		 * @brief Checks the connected timer continues scrolling when no more pointer events arrive.
		 */
		void nativeSelectionAutoScrollTimerContinuesWithoutMouseMovement()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareSelectionScrollView(view, true));
			QTextBrowser *const top = findSplitOutputBrowsers(view).first;
			QVERIFY(top);
			QWidget *const viewport = top->viewport();
			const auto   release = qScopeGuard([viewport] { QTest::mouseRelease(viewport, Qt::LeftButton); });
			const QPoint outside = viewport->mapToGlobal(QPoint(20, -30));
			QCursor::setPos(outside);
			QCoreApplication::processEvents();
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
			moveSelectionScrollPointer(*top, outside);
			const int before = view.outputScrollPosition();
			QTRY_VERIFY(view.outputScrollPosition() < before);
			QVERIFY(view.m_nativeOutputSelection.dragging);
		}

		/**
		 * @brief Covers selection confinement for drags originating in either split pane.
		 */
		void splitSelectionDragStaysInOriginatingPane_data()
		{
			QTest::addColumn<bool>("liveOrigin");
			QTest::newRow("upper-origin") << false;
			QTest::newRow("live-origin") << true;
		}

		/**
		 * @brief Checks source-pane endpoints on movement, auto-scroll ticks, release and copying.
		 */
		void splitSelectionDragStaysInOriginatingPane()
		{
			QFETCH(bool, liveOrigin);
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareSelectionScrollView(view));
			const auto [top, live] = findSplitOutputBrowsers(view);
			QVERIFY(top);
			QVERIFY(live);
			QTextBrowser *const source          = liveOrigin ? live : top;
			QTextBrowser *const other           = liveOrigin ? top : live;
			QWidget *const      viewport        = source->viewport();
			const QPoint        originalPointer = QCursor::pos();
			const auto          release         = qScopeGuard(
			    [viewport, originalPointer]
			    {
				    QTest::mouseRelease(viewport, Qt::LeftButton);
				    QCursor::setPos(originalPointer);
			    });
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
			const auto   anchor = view.m_nativeOutputSelection.anchor;
			const QPoint destination =
			    other->viewport()->mapToGlobal(QPoint(20, other->viewport()->height() / 2));
			moveSelectionScrollPointer(*source, destination);
			QCOMPARE(view.m_nativeOutputSelection.sourceView, liveOrigin ? view.m_liveOutput : view.m_output);
			QVERIFY(view.m_nativeOutputSelection.dragging);
			WorldView::NativeOutputPosition expected;
			const int edge = liveOrigin ? viewport->rect().top() : viewport->rect().bottom();
			QVERIFY(view.nativeOutputHitTest(view.m_nativeOutputSelection.sourceView, QPoint(20, edge),
			                                 expected));
			QCOMPARE(view.m_nativeOutputSelection.cursor.line, expected.line);
			QCOMPARE(view.m_nativeOutputSelection.cursor.column, expected.column);
			QCOMPARE(view.m_selectionAutoScrollTimer->isActive(), !liveOrigin);
			const int scrollBefore = view.outputScrollPosition();
			view.nativeOutputSelectionAutoScrollTick();
			if (liveOrigin)
				QCOMPARE(view.outputScrollPosition(), scrollBefore);
			else
				QVERIFY(view.outputScrollPosition() > scrollBefore);
			QVERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.nativeOutputHitTest(view.m_nativeOutputSelection.sourceView, QPoint(20, edge),
			                                 expected));
			QCOMPARE(view.m_nativeOutputSelection.cursor.line, expected.line);
			QCOMPARE(view.m_nativeOutputSelection.cursor.column, expected.column);
			QCOMPARE(view.m_nativeOutputSelection.anchor.line, anchor.line);
			QCOMPARE(view.m_nativeOutputSelection.anchor.column, anchor.column);
			QCOMPARE(live->verticalScrollBar()->value(), live->verticalScrollBar()->maximum());

			const QPoint releaseGlobal =
			    other->viewport()->mapToGlobal(QPoint(90, other->viewport()->height() / 2));
			const QPoint releaseLocal = viewport->mapFromGlobal(releaseGlobal);
			QMouseEvent  releaseEvent(QEvent::MouseButtonRelease, QPointF(releaseLocal),
			                          QPointF(releaseGlobal), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			QCoreApplication::sendEvent(viewport, &releaseEvent);
			QVERIFY(view.nativeOutputHitTest(view.m_nativeOutputSelection.sourceView, QPoint(90, edge),
			                                 expected));
			QCOMPARE(view.m_nativeOutputSelection.cursor.line, expected.line);
			QCOMPARE(view.m_nativeOutputSelection.cursor.column, expected.column);
			QVERIFY(!view.m_nativeOutputSelection.dragging);
			QVERIFY(!view.m_selectionAutoScrollTimer->isActive());
			QVERIFY(view.hasOutputSelection());
			const QString                   selected = view.outputSelectionText();
			const auto                     &lines    = view.nativeOutputRenderLines();
			WorldView::NativeOutputPosition otherPosition;
			QVERIFY(view.nativeOutputHitTest(liveOrigin ? view.m_output : view.m_liveOutput,
			                                 other->viewport()->rect().center(), otherPosition));
			QVERIFY(!selected.contains(lines.at(otherPosition.line).text));
			view.copySelection();
			QCOMPARE(QGuiApplication::clipboard()->text(), selected);
		}

		/**
		 * @brief Covers highlight ownership in both split panes, including shared selected buffer ranges.
		 */
		void splitSelectionHighlightStaysInOriginatingPane_data()
		{
			QTest::addColumn<bool>("liveOrigin");
			QTest::newRow("upper-origin") << false;
			QTest::newRow("live-origin") << true;
		}

		/**
		 * @brief Confirms selected text changes pixels only in the pane that owns the selection.
		 */
		void splitSelectionHighlightStaysInOriginatingPane()
		{
			QFETCH(bool, liveOrigin);
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareSelectionScrollView(view));
			QWidget *const canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			const auto &lines    = view.nativeOutputRenderLines();
			const int   lastLine = boundedSizeToInt(lines.size()) - 1;
			view.setNativeOutputSelection(liveOrigin ? view.m_liveOutput : view.m_output, {0, 0},
			                              {lastLine, boundedSizeToInt(lines.at(lastLine).text.size())},
			                              false);
			/**
			 * @brief Paints current output synchronously without processing pending timer events.
			 * @return Rendered output image.
			 */
			const auto render = [&view, canvas]
			{
				QImage image(canvas->size(), QImage::Format_ARGB32_Premultiplied);
				image.fill(Qt::transparent);
				{
					QPainter painter(&image);
					view.paintNativeOutputCanvas(&painter, QRegion(image.rect()));
				}
				return image;
			};
			const QImage selected = render();
			view.clearNativeOutputSelection();
			const QImage unselected = render();
			const QRect  sourceRect =
			    view.nativeOutputPaneRect(liveOrigin ? view.m_liveOutput : view.m_output);
			const QRect otherRect = view.nativeOutputPaneRect(liveOrigin ? view.m_output : view.m_liveOutput);
			QVERIFY(!sourceRect.isEmpty());
			QVERIFY(!otherRect.isEmpty());
			QVERIFY(selected.copy(sourceRect) != unselected.copy(sourceRect));
			QCOMPARE(selected.copy(otherRect), unselected.copy(otherRect));
		}

		/**
		 * @brief Preserves a live-pane drag when collapse transfers its selection to the expanded primary pane.
		 */
		void nativeSelectionDragFollowsLivePaneCollapse()
		{
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareSelectionScrollView(view));
			const auto [top, live] = findSplitOutputBrowsers(view);
			QVERIFY(top);
			QVERIFY(live);
			QWidget *const viewport = live->viewport();
			const auto release = qScopeGuard([viewport] { QTest::mouseRelease(viewport, Qt::LeftButton); });
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, viewport->rect().center());
			moveSelectionScrollPointer(*live, viewport->mapToGlobal(QPoint(10, 10)));
			const auto anchor = view.m_nativeOutputSelection.anchor;
			view.scrollOutputToEnd();
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(view.m_nativeOutputSelection.sourceView, view.m_output);
			QVERIFY(view.m_nativeOutputSelection.dragging);
			QCOMPARE(view.m_nativeOutputSelection.anchor.line, anchor.line);
			QCOMPARE(view.m_nativeOutputSelection.anchor.column, anchor.column);
			moveSelectionScrollPointer(*top, top->viewport()->mapToGlobal(QPoint(20, 20)));
			WorldView::NativeOutputPosition expected;
			QVERIFY(view.nativeOutputHitTest(view.m_output, QPoint(20, 20), expected));
			QCOMPARE(view.m_nativeOutputSelection.cursor.line, expected.line);
			QCOMPARE(view.m_nativeOutputSelection.cursor.column, expected.column);
			QTest::mouseRelease(top->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(90, 30));
			QVERIFY(view.nativeOutputHitTest(view.m_output, QPoint(90, 30), expected));
			QCOMPARE(view.m_nativeOutputSelection.cursor.line, expected.line);
			QCOMPARE(view.m_nativeOutputSelection.cursor.column, expected.column);
			QVERIFY(!view.m_nativeOutputSelection.dragging);
			QVERIFY(view.hasOutputSelection());
		}

		void selectionTracksAcrossHeadTrimWhileVisibleThenPersistsOutOfViewport()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("90"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 90; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("trim-track-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QVERIFY(lines.size() >= 12);
			const qsizetype selectedLineIndex = lines.size() - 8;
			const QString  &selectedText      = lines.at(selectedLineIndex);
			view.selectOutputRange(boundedSizeToInt(selectedLineIndex), 0,
			                       boundedSizeToInt(selectedText.size()));
			QTRY_COMPARE(view.outputSelectionText(), selectedText);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("trim-track-tail-primer"), true);
			QCoreApplication::processEvents();
			QTRY_COMPARE(view.outputSelectionText(), selectedText);

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			const int lineHeight              = qMax(1, QFontMetrics(browser->font()).lineSpacing());
			const int visibleLinesEstimate    = qMax(1, bar->pageStep() / lineHeight);
			const int appendCountForOutOfView = visibleLinesEstimate + 8;
			for (int i = 0; i < appendCountForOutOfView; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("trim-track-tail-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QTRY_VERIFY(view.hasOutputSelection());
			QTRY_COMPARE(view.outputSelectionText(), selectedText);
			QVERIFY(view.outputLines().contains(selectedText));
			resetTestState();
		}

		void selectionPersistsWhenManualScrollMovesSelectedRangeOutOfView()
		{
			resetTestState();

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 260; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("manual-clear-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QVERIFY(lines.size() >= 4);
			const qsizetype selectedLineIndex = lines.size() - 2;
			const QString  &selectedText      = lines.at(selectedLineIndex);
			view.selectOutputRange(boundedSizeToInt(selectedLineIndex), 0,
			                       boundedSizeToInt(selectedText.size()));
			QTRY_COMPARE(view.outputSelectionText(), selectedText);

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			bar->setValue(bar->minimum());
			QCoreApplication::processEvents();

			QTRY_VERIFY(view.hasOutputSelection());
			QTRY_COMPARE(view.outputSelectionText(), selectedText);
			QVERIFY(view.outputLines().contains(selectedText));
			resetTestState();
		}

		void clearingOffscreenSelectionDoesNotRequestFullNativeRepaint()
		{
			resetTestState();

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 260; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("offscreen-repaint-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			QVERIFY(view.m_nativeOutputCanvas);

			view.m_nativeOutputCanvas->repaint();
			QCoreApplication::processEvents();
			QVERIFY(view.m_nativePrimaryPaintState.valid);

			const QStringList lines = view.outputLines();
			QVERIFY(lines.size() >= 4);
			const qsizetype selectedLineIndex = lines.size() - 2;
			const QString  &selectedText      = lines.at(selectedLineIndex);
			view.selectOutputRange(boundedSizeToInt(selectedLineIndex), 0,
			                       boundedSizeToInt(selectedText.size()));
			QTRY_COMPARE(view.outputSelectionText(), selectedText);

			bar->setValue(bar->minimum());
			QCoreApplication::processEvents();
			view.m_nativeOutputCanvas->repaint();
			QCoreApplication::processEvents();
			QVERIFY(view.hasOutputSelection());
			QCOMPARE(view.outputSelectionText(), selectedText);
			QVERIFY(!view.nativeOutputSelectionRepaintRect(view.m_nativeOutputSelection).isValid());

			view.m_nativeOutputRepaintQueued = false;
			view.m_nativeOutputRepaintAll    = false;
			view.m_nativeOutputRepaintRegion = {};
			view.clearNativeOutputSelection(true);
			QVERIFY(!view.m_nativeOutputRepaintQueued);
			QVERIFY(!view.m_nativeOutputRepaintAll);
			QVERIFY(view.m_nativeOutputRepaintRegion.isEmpty());
			QVERIFY(!view.hasOutputSelection());
			resetTestState();
		}

		void splitTopSelectionPersistsWhenManualScrollMovesItOutOfView()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 320; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("split-clear-%1").arg(i, 3, 10, QLatin1Char('0')), true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar = splitTop->verticalScrollBar();
			QVERIFY(topBar);

			auto selectWordInView = [&view](const QTextBrowser *target, const QVector<QPoint> &points)
			{
				for (const QPoint &point : points)
				{
					QTest::mouseDClick(target->viewport(), Qt::LeftButton, Qt::NoModifier, point);
					QCoreApplication::processEvents();
					if (view.hasOutputSelection() && !view.outputSelectionText().isEmpty())
						return view.outputSelectionText();
				}
				return QString{};
			};

			const QVector<QPoint> topProbePoints{
			    splitTop->viewport()->rect().center(),
			    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 3)),
			    QPoint(24, qMax(8, splitTop->viewport()->rect().height() / 2)),
			};
			const QString selectedText = selectWordInView(splitTop, topProbePoints);
			QVERIFY(!selectedText.isEmpty());
			QVERIFY(selectedText.startsWith(QStringLiteral("split-clear-")));

			const int startValue = topBar->value();
			const int step       = qMax(1, topBar->pageStep());
			topBar->setValue(qMin(topBar->maximum(), startValue + (step * 2)));
			QCoreApplication::processEvents();

			QTRY_VERIFY(view.hasOutputSelection());
			QTRY_COMPARE(view.outputSelectionText(), selectedText);
			QVERIFY(view.outputLines().contains(selectedText));
			resetTestState();
		}

		void collapsedSplitPreservesLivePaneSelection()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("collapse-hidden-live-%1").arg(i),
				                                            true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("collapse_hidden_live_token"), true);
			QCoreApplication::processEvents();

			QTextBrowser *topBrowser = findVisibleOutputBrowser(view);
			QVERIFY(topBrowser);
			const QPointF localPos(topBrowser->viewport()->rect().center());
			const QPointF globalPos(topBrowser->viewport()->mapToGlobal(localPos.toPoint()));
			QWheelEvent   wheelUp(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
			                      Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(topBrowser->viewport(), &wheelUp);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			const QVector<QPoint> liveProbePoints{
			    QPoint(24, qMax(8, splitBottom->viewport()->rect().height() - 12)),
			    splitBottom->viewport()->rect().center(),
			    QPoint(24, qMax(8, splitBottom->viewport()->rect().height() / 2)),
			};
			QString selectedText;
			for (const QPoint &point : liveProbePoints)
			{
				QTest::mouseDClick(splitBottom->viewport(), Qt::LeftButton, Qt::NoModifier, point);
				QCoreApplication::processEvents();
				if (view.hasOutputSelection() && !view.outputSelectionText().isEmpty())
				{
					selectedText = view.outputSelectionText();
					break;
				}
			}
			QVERIFY(!selectedText.isEmpty());

			for (int i = 0; i < 120 && view.isScrollbackSplitActive(); ++i)
			{
				QWheelEvent wheelDown(localPos, globalPos, QPoint(0, 0), QPoint(0, -120), Qt::NoButton,
				                      Qt::NoModifier, Qt::NoScrollPhase, false);
				QCoreApplication::sendEvent(topBrowser->viewport(), &wheelDown);
				QCoreApplication::processEvents();
			}
			QTRY_VERIFY(!view.isScrollbackSplitActive());
			QTRY_COMPARE(view.outputSelectionText(), selectedText);
			QVERIFY(view.hasOutputSelection());
			resetTestState();
		}

		void nativeOutputRendererCreatesCanvas()
		{
			{
				WorldView view;
				view.resize(900, 640);
				view.show();
				setTestRuntimeObserver(view, runtimeForTest());
				QCoreApplication::processEvents();
				auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
				QVERIFY(nativeCanvas);
				QVERIFY(nativeCanvas->isVisible());
			}
		}

		void runtimeSettingsKeepNativeOutputCanvasVisible()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("toggle-runtime-output"), true);
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);
			QVERIFY(nativeCanvas->isVisible());
			QVERIFY(view.outputLines().contains(QStringLiteral("toggle-runtime-output")));
			view.applyRuntimeSettingsWithoutOutputRebuild();
			QCoreApplication::processEvents();

			QVERIFY(nativeCanvas->isVisible());
			QVERIFY(view.outputLines().contains(QStringLiteral("toggle-runtime-output")));
			resetTestState();
		}

		void nativeOutputRendererPaintsPlainRuntimeLines()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("native-plain-line"), true);
			nativeCanvas->update();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 1);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("native-plain-line"));
			resetTestState();
		}

		void nativeOutputRendererPaintsStyledBackgroundRuns()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			WorldRuntime::StyleSpan span;
			span.length = boundedSizeToInt(QStringLiteral("styled-background").size());
			span.fore   = QColor(QStringLiteral("#ffffff"));
			span.back   = QColor(QStringLiteral("#ff0000"));
			span.bold   = true;
			span.italic = true;

			runtimeOutputForTest(view).appendOutputTextStyled(QStringLiteral("styled-background"), {span},
			                                                  true);
			QCoreApplication::processEvents();

			nativeCanvas->update();
			QCoreApplication::processEvents();

			const QImage image = nativeCanvas->grab().toImage();
			QVERIFY(!image.isNull());

			bool hasRedBackgroundPixel = false;
			for (int y = 0; y < image.height() && !hasRedBackgroundPixel; ++y)
			{
				for (int x = 0; x < image.width(); ++x)
				{
					const QColor color = image.pixelColor(x, y);
					if (color.red() > 200 && color.green() < 80 && color.blue() < 80)
					{
						hasRedBackgroundPixel = true;
						break;
					}
				}
			}
			QVERIFY(hasRedBackgroundPixel);
			resetTestState();
		}

		void nativeOutputRendererAppliesLowOpacityMutedYellowSelectionMask()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("output_text_colour"), QStringLiteral("#FFFFFF"));
			setTestWorldAttribute(QStringLiteral("output_background_colour"), QStringLiteral("#000000"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();

			QWidget *const nativeCanvas = findNativeOutputCanvas(view);
			QVERIFY(nativeCanvas);
			const QString           selectedText = QStringLiteral("MMMM    MMMM    MMMM    ");
			WorldRuntime::StyleSpan span;
			span.length    = boundedSizeToInt(selectedText.size());
			span.fore      = QColor(QStringLiteral("#FF00FF"));
			span.back      = QColor(QStringLiteral("#000000"));
			span.bold      = true;
			span.italic    = true;
			span.underline = true;
			runtimeOutputForTest(view).appendOutputTextStyled(selectedText, {span}, true);
			QCoreApplication::processEvents();
			constexpr int selectionStart = 8;
			constexpr int selectionEnd   = 16;
			view.selectOutputRange(0, selectionStart, selectionEnd);
			nativeCanvas->repaint();

			const QImage image = nativeCanvas->grab().toImage().convertToFormat(QImage::Format_ARGB32);
			QVERIFY(!image.isNull());
			auto canvasRangeRect = [&view, nativeCanvas](const int start, const int end, QRect &rangeRect)
			{
				rangeRect                   = {};
				QTextBrowser *const browser = findVisibleOutputBrowser(view);
				if (!browser)
					return false;
				for (int column = start; column < end; ++column)
				{
					QRect globalRect;
					if (!view.nativeOutputCharacterRect(reinterpret_cast<WrapTextBrowser *>(browser),
					                                    {0, column}, globalRect))
						return false;
					const QRect canvasRect(nativeCanvas->mapFromGlobal(globalRect.topLeft()),
					                       globalRect.size());
					rangeRect = rangeRect.united(canvasRect);
				}
				return !rangeRect.isEmpty();
			};
			QRect prefixRect;
			QRect selectedRect;
			QRect suffixRect;
			QVERIFY(canvasRangeRect(1, selectionStart, prefixRect));
			QVERIFY(canvasRangeRect(selectionStart + 1, selectionEnd, selectedRect));
			QVERIFY(canvasRangeRect(selectionEnd + 1, boundedSizeToInt(selectedText.size()), suffixRect));
			const QImage prefixImage   = image.copy(prefixRect.intersected(image.rect()));
			const QImage selectedImage = image.copy(selectedRect.intersected(image.rect()));
			const QImage suffixImage   = image.copy(suffixRect.intersected(image.rect()));
			QVERIFY(!prefixImage.isNull());
			QVERIFY(!selectedImage.isNull());
			QVERIFY(!suffixImage.isNull());
			constexpr QColor maskedBackground(50, 45, 22);
			constexpr QColor maskedForeground(241, 45, 213);
			constexpr QColor originalBackground(0, 0, 0);
			constexpr QColor originalForeground(255, 0, 255);
			QVERIFY(countPixelsNearColor(selectedImage, maskedBackground, 3) > 20);
			QVERIFY(countPixelsNearColor(selectedImage, maskedForeground, 3) > 20);
			for (const QImage &unselectedImage : {prefixImage, suffixImage})
			{
				QVERIFY(countPixelsNearColor(unselectedImage, originalBackground, 3) > 20);
				QVERIFY(countPixelsNearColor(unselectedImage, originalForeground, 3) > 5);
				QCOMPARE(countPixelsNearColor(unselectedImage, maskedBackground, 3), 0);
				QCOMPARE(countPixelsNearColor(unselectedImage, maskedForeground, 3), 0);
			}
			const WorldRuntime::LineEntry &storedLine = runtimeForTest()->lines().constLast();
			QCOMPARE(storedLine.spans.size(), qsizetype{1});
			QCOMPARE(storedLine.spans.constFirst().fore, QColor(QStringLiteral("#FF00FF")));
			QCOMPARE(storedLine.spans.constFirst().back, QColor(QStringLiteral("#000000")));
			QVERIFY(storedLine.spans.constFirst().bold);
			QVERIFY(storedLine.spans.constFirst().italic);
			QVERIFY(storedLine.spans.constFirst().underline);
			resetTestState();
		}

		void nativeOutputRendererLeavesSingleLongLineUnwrappedWithoutEmbeddedBreaks()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			const QString longLine = QStringLiteral("native wrap test ") + QString(180, QLatin1Char('w'));
			runtimeOutputForTest(view).appendOutputText(longLine, true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 1);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_visual_row_count").toInt(), 1);
			resetTestState();
		}

		void nativeOutputRendererRespectsEmbeddedLineBreaksInLocalOutput()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("80"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			const QString wrappedLocalText = QStringLiteral("local one\nlocal two\nlocal three");
			runtimeForTest()->addLine(wrappedLocalText, WorldRuntime::LineOutput, true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 1);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_visual_row_count").toInt() >= 3);
			resetTestState();
		}

		void nativeOutputRendererRuntimeOutputUsesConfiguredWrapColumn()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("12"));
			setTestWorldAttribute(QStringLiteral("indent_paras"), QStringLiteral("0"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			appendRuntimeOutputText(view, QStringLiteral("alpha beta gamma\nshort"), {}, true, true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QCOMPARE(lines.size(), 3);
			QCOMPARE(lines.at(0), QStringLiteral("alpha beta "));
			QCOMPARE(lines.at(1), QStringLiteral("gamma"));
			QCOMPARE(lines.at(2), QStringLiteral("short"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 3);
			resetTestState();
		}

		void nativeOutputRendererLuaStyleNoteRecordsThroughRuntimeLineBuffer()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendNoteText(QStringLiteral("lua-note-path"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const IndexedRingBuffer<WorldRuntime::LineEntry> &runtimeLines = runtimeForTest()->lines();
			QCOMPARE(runtimeLines.size(), 1);
			QCOMPARE(runtimeLines.constFirst().text, QStringLiteral("lua-note-path"));
			QVERIFY((runtimeLines.constFirst().flags & WorldRuntime::LineNote) != 0);
			QVERIFY(runtimeLines.constFirst().hardReturn);
			QVERIFY(!runtimeLines.constFirst().spans.isEmpty());
			QCOMPARE(view.outputLines(), QStringList{QStringLiteral("lua-note-path")});
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("lua-note-path"));
			resetTestState();
		}

		void nativeOutputRendererStyledPluginOutputUsesConfiguredWrapColumn()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("12"));
			setTestWorldAttribute(QStringLiteral("indent_paras"), QStringLiteral("0"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			const QString text = QStringLiteral("alpha beta gamma");
			appendRuntimeOutputText(
			    view, text,
			    {makeFullSpan(text, QColor(QStringLiteral("#ff0000")), QColor(QStringLiteral("#000000")))},
			    true, true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QCOMPARE(lines.size(), 2);
			QCOMPARE(lines.at(0), QStringLiteral("alpha beta "));
			QCOMPARE(lines.at(1), QStringLiteral("gamma"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 2);
			resetTestState();
		}

		void nativeOutputRendererPluginOutputUsesAutomaticLocalWrapColumn()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("40"));
			setTestWorldAttribute(QStringLiteral("indent_paras"), QStringLiteral("0"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			appendRuntimeOutputText(view,
			                        QStringLiteral("one two three four five six seven eight nine ten "
			                                       "eleven twelve thirteen fourteen!"),
			                        {}, true, true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QVERIFY(lines.size() >= 2);
			for (const QString &line : lines)
				QVERIFY(line.size() <= 80);
			QVERIFY(lines.join(QLatin1Char(' ')).contains(QStringLiteral("fourteen")));
			resetTestState();
		}

		void nativeOutputRendererComposesPluginFragmentsUntilExplicitHardBreak()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			QVector<WorldRuntime::LineEntry> lines{
			    makeRuntimeLine(QStringLiteral("Sample output title"), WorldRuntime::LineOutput, true, 100),
			    makeRuntimeLine(QStringLiteral("A"), WorldRuntime::LineNote, false, 101),
			    makeRuntimeLine(QStringLiteral(" <---("), WorldRuntime::LineNote, false, 102),
			    makeRuntimeLine(QStringLiteral("B"), WorldRuntime::LineNote, false, 103),
			    makeRuntimeLine(QStringLiteral(")---> "), WorldRuntime::LineNote, false, 104),
			    makeRuntimeLine(QStringLiteral("C"), WorldRuntime::LineNote, false, 105),
			    makeRuntimeLine(QString(), WorldRuntime::LineNote, true, 106),
			    makeRuntimeLine(QStringLiteral("<1000aa 2000bb 3000cc>"), WorldRuntime::LineOutput, true,
				                107)};
			runtimeForTest()->replaceOutputLines(lines);
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(view.outputLines().size(), 3);
			QCOMPARE(view.outputLines().at(0), QStringLiteral("Sample output title"));
			QCOMPARE(view.outputLines().at(1), QStringLiteral("A <---(B)---> C"));
			QCOMPARE(view.outputLines().at(2), QStringLiteral("<1000aa 2000bb 3000cc>"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("<1000aa 2000bb 3000cc>"));
			resetTestState();
		}

		void nativeOutputRendererComposesLivePluginFragmentsBeforePrompt()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("Sample output title"), true);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("A"), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral(" <---("), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("B"), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral(")---> "), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("C"), false);
			runtimeOutputForTest(view).appendNoteText(QString(), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("<1000aa 2000bb 3000cc>"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(view.outputLines().size(), 3);
			QCOMPARE(view.outputLines().at(0), QStringLiteral("Sample output title"));
			QCOMPARE(view.outputLines().at(1), QStringLiteral("A <---(B)---> C"));
			QCOMPARE(view.outputLines().at(2), QStringLiteral("<1000aa 2000bb 3000cc>"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("<1000aa 2000bb 3000cc>"));
			resetTestState();
		}

		void nativeOutputRendererPartialPromptSurvivesPluginInsertBeforeFinalPrompt()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("room description"), true);
			view.updatePartialOutputText(QStringLiteral("<1000aa 2000bb> "));
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QVERIFY(view.outputLines().contains(QStringLiteral("<1000aa 2000bb> ")));

			runtimeOutputForTest(view).appendNoteText(QStringLiteral("[fixture: alpha / beta text]"), true);
			view.updatePartialOutputText(QStringLiteral("<1000aa 2000bb> "));
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QStringList lines = view.outputLines();
			QVERIFY(lines.contains(QStringLiteral("room description")));
			QVERIFY(lines.contains(QStringLiteral("[fixture: alpha / beta text]")));
			QCOMPARE(lines.constLast(), QStringLiteral("<1000aa 2000bb> "));

			view.clearPartialOutput();
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("<1000aa 2000bb> look"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			lines = view.outputLines();
			QVERIFY(lines.contains(QStringLiteral("[fixture: alpha / beta text]")));
			QCOMPARE(lines.constLast(), QStringLiteral("<1000aa 2000bb> look"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("<1000aa 2000bb> look"));
			resetTestState();
		}

		void nativeOutputRendererClearsPartialPromptOverlayBeforePluginAnchoredPrompt()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			const QString prompt = QStringLiteral("[Fixture][TEST]<1000aa 2000bb 3000cc> ");
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("room description"), true);
			view.updatePartialOutputText(prompt);
			QCoreApplication::processEvents();
			nativeCanvas->repaint();
			QCoreApplication::processEvents();
			QVERIFY(view.outputLines().contains(prompt));

			view.clearPartialOutput();
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("["), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("123"), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral(", "), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("4567"), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("]"), true);
			runtimeOutputForTest(view).appendOutputText(prompt, true);
			QCoreApplication::processEvents();
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QVERIFY(lines.contains(QStringLiteral("[123, 4567]")));
			QCOMPARE(lines.constLast(), prompt);
			QVERIFY(!lines.contains(QStringLiteral("[123, 4567]<1000aa 2000bb 3000cc> ")));
			QVERIFY(std::ranges::none_of(lines, [](const QString &line)
			                             { return line == QStringLiteral("<1000aa 2000bb 3000cc> "); }));
			resetTestState();
		}

		void nativeOutputRendererKeepsVectorOrderWhenInsertedLineNumberIsNewerThanPrompt()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			QVector<WorldRuntime::LineEntry> lines{
			    makeRuntimeLine(QStringLiteral("room description"), WorldRuntime::LineOutput, true, 100),
			    makeRuntimeLine(QStringLiteral("[fixture: alpha / beta text]"), WorldRuntime::LineNote, true,
				                300),
			    makeRuntimeLine(QStringLiteral("<1000aa 2000bb 3000cc>"), WorldRuntime::LineOutput, true,
				                200)};
			runtimeForTest()->replaceOutputLines(lines);
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(view.outputLines().size(), 3);
			QCOMPARE(view.outputLines().at(0), QStringLiteral("room description"));
			QCOMPARE(view.outputLines().at(1), QStringLiteral("[fixture: alpha / beta text]"));
			QCOMPARE(view.outputLines().at(2), QStringLiteral("<1000aa 2000bb 3000cc>"));
			resetTestState();
		}

		void nativeOutputRendererLuaOutputApiShapesWrapAndComposeConsistently()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("12"));
			setTestWorldAttribute(QStringLiteral("indent_paras"), QStringLiteral("0"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendNoteText(QStringLiteral("tell "), false);
			runtimeOutputForTest(view).appendNoteTextStyled(
			    QStringLiteral("colour-tell "),
			    {makeFullSpan(QStringLiteral("colour-tell "), QColor(QStringLiteral("#00ff00")),
				              QColor(QStringLiteral("#000000")))},
			    false);
			appendRuntimeOutputText(view, QStringLiteral("note alpha beta gamma"), {}, true, true);
			appendRuntimeOutputText(
			    view, QStringLiteral("colour note delta epsilon"),
			    {makeFullSpan(QStringLiteral("colour note delta epsilon"), QColor(QStringLiteral("#ff0000")),
				              QColor(QStringLiteral("#000000")))},
			    true, true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const QStringList lines    = view.outputLines();
			const QString     combined = lines.join(QString());
			QVERIFY(combined.contains(QStringLiteral("tell colour-tell note alpha beta gamma")));
			QVERIFY(lines.size() >= 4);
			QVERIFY(lines.contains(QStringLiteral("colour note ")));
			QVERIFY(lines.contains(QStringLiteral("delta ")));
			QCOMPARE(lines.constLast(), QStringLiteral("epsilon"));
			QVERIFY(std::ranges::any_of(runtimeForTest()->lines(), [](const WorldRuntime::LineEntry &line)
			                            { return (line.flags & WorldRuntime::LineNote) != 0; }));
			resetTestState();
		}

		void nativeOutputRendererTelnetPayloadFlowsThroughConfiguredWrap()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("12"));
			setTestWorldAttribute(QStringLiteral("indent_paras"), QStringLiteral("0"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			TelnetProcessor processor;
			QByteArray      incoming = QByteArrayLiteral("alpha beta gamma\nprompt tail");
			incoming.append(static_cast<char>(0xFF));
			incoming.append(static_cast<char>(0xFF));
			incoming.append(QByteArrayLiteral(" done"));
			const QByteArray processed = processor.processBytes(incoming);

			appendRuntimeOutputText(view, QString::fromUtf8(processed), {}, false, false);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QVERIFY(lines.contains(QStringLiteral("alpha beta ")));
			QVERIFY(lines.contains(QStringLiteral("gamma")));
			QVERIFY(lines.join(QString()).contains(QStringLiteral("prompt tail")));
			QVERIFY(lines.constLast().contains(QStringLiteral("done")));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(), lines.constLast());
			resetTestState();
		}

		void nativeOutputRendererMxpSendLinkSurvivesParserWrapAndRestitch()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("8"));

			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 8; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("mxp-primer-%1").arg(i), true);

			TelnetProcessor processor;
			processor.setUseMxp(eOnCommandMXP);
			QByteArray mxpStart;
			mxpStart.append(static_cast<char>(0xFF));
			mxpStart.append(static_cast<char>(0xFA));
			mxpStart.append(static_cast<char>(91));
			mxpStart.append(static_cast<char>(0xFF));
			mxpStart.append(static_cast<char>(0xF0));
			processor.processBytes(mxpStart);
			QVERIFY(processor.isMxpEnabled());

			const QByteArray output = processor.processBytes(
			    QByteArrayLiteral("\x1b[1z<SEND href='look portal'>look portal</SEND>\n"));
			QCOMPARE(output, QByteArrayLiteral("look portal\n"));
			const QList<TelnetProcessor::MxpEvent> events = processor.takeMxpEvents();
			QCOMPARE(events.size(), 2);

			WorldRuntime::StyleSpan span;
			span.length     = boundedSizeToInt(QByteArrayLiteral("look portal").size());
			span.actionType = WorldRuntime::ActionSend;
			span.action = QString::fromUtf8(events.constFirst().attributes.value(QByteArrayLiteral("href")));
			appendRuntimeOutputText(view, QString::fromUtf8(output.chopped(1)), {span}, false, true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("<mxp-prompt>"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QVERIFY(!view.outputLines().contains(QStringLiteral("mxp-primer-0")));
			QVERIFY(view.outputLines().contains(QStringLiteral("look portal")));
			QCOMPARE(view.outputLines().constLast(), QStringLiteral("<mxp-prompt>"));

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint anchorPoint = findHyperlinkPoint(view, *browser, span.action);
			QVERIFY2(anchorPoint.x() >= 0 && anchorPoint.y() >= 0,
			         "Expected parsed MXP SEND link in rendered output.");
			resetTestState();
		}

		void nativeOutputRendererOsc8LinkSurvivesParserWrapAndRestitch()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("8"));

			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 8; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("osc-primer-%1").arg(i), true);

			const QString href = QStringLiteral("https://example.org/osc8-parser");
			QByteArray    bytes;
			bytes.append(QByteArrayLiteral("\x1b]8;;"));
			bytes.append(href.toUtf8());
			bytes.append('\a');
			bytes.append(QByteArrayLiteral("open portal"));
			bytes.append(QByteArrayLiteral("\x1b]8;;\a"));

			QMudAnsiStreamState              streamState;
			QMudStyledTextState              styleState;
			const auto                       colorResolver = [](int) { return QString(); };
			QString                          plainText;
			QVector<WorldRuntime::StyleSpan> spans = spansFromStyledChunks(
			    qmudParseAnsiSgrChunks(bytes, streamState, QString(), QString(), colorResolver, colorResolver,
				                       colorResolver, [](QByteArrayView data)
				                       { return QString::fromUtf8(data); }, styleState,
				                       {WorldRuntime::ActionNone, WorldRuntime::ActionSend,
				                        WorldRuntime::ActionPrompt, WorldRuntime::ActionHyperlink}),
			    plainText);

			QCOMPARE(plainText, QStringLiteral("open portal"));
			appendRuntimeOutputText(view, plainText, spans, false, true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("<osc-prompt>"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QVERIFY(!view.outputLines().contains(QStringLiteral("osc-primer-0")));
			QVERIFY(view.outputLines().contains(QStringLiteral("open portal")));
			QCOMPARE(view.outputLines().constLast(), QStringLiteral("<osc-prompt>"));

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint anchorPoint = findHyperlinkPoint(view, *browser, href);
			QVERIFY2(anchorPoint.x() >= 0 && anchorPoint.y() >= 0,
			         "Expected parsed OSC8 link in rendered output.");
			resetTestState();
		}

		void nativeOutputRendererPendingLuaOutputAfterReloadRestoreKeepsOrdering()
		{
			resetTestState();

			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			QVector<WorldRuntime::LineEntry> restoredLines{
			    makeRuntimeLine(QStringLiteral("restore-room"), WorldRuntime::LineOutput, true, 10),
			    makeRuntimeLine(QStringLiteral("<restore-prompt>"), WorldRuntime::LineOutput, true, 11)};
			runtimeForTest()->replaceOutputLines(restoredLines);

			const bool queued = QMetaObject::invokeMethod(
			    &view,
			    [&view]
			    {
				    runtimeOutputForTest(view).appendNoteText(QStringLiteral("[queued-lua-output]"), true);
				    runtimeOutputForTest(view).appendOutputText(QStringLiteral("<queued-prompt>"), true);
			    },
			    Qt::QueuedConnection);
			QVERIFY(queued);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QVERIFY(lines.contains(QStringLiteral("restore-room")));
			QVERIFY(lines.contains(QStringLiteral("<restore-prompt>")));
			QVERIFY(lines.contains(QStringLiteral("[queued-lua-output]")));
			QCOMPARE(lines.constLast(), QStringLiteral("<queued-prompt>"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("<queued-prompt>"));
			resetTestState();
		}

		void wrapRelatedWorldSettingChangesDoNotRewrapExistingNativeOutput()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("80"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			const QString wrappedLine = QStringLiteral("first\nsecond\nthird");
			runtimeForTest()->addLine(wrappedLine, WorldRuntime::LineOutput, true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_visual_row_count").toInt(), 3);
			QTRY_COMPARE(view.outputLines().size(), 1);
			QCOMPARE(view.outputLines().constFirst(), wrappedLine);

			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("120"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_visual_row_count").toInt(), 3);
			QTRY_COMPARE(view.outputLines().size(), 1);
			QCOMPARE(view.outputLines().constFirst(), wrappedLine);
			resetTestState();
		}

		void miniWindowMarginChangesDoNotRewrapExistingNativeOutput()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("80"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			const QString wrappedLine = QStringLiteral("alpha\nbeta\ngamma");
			runtimeForTest()->addLine(wrappedLine, WorldRuntime::LineOutput, true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_visual_row_count").toInt(), 3);
			QTRY_COMPARE(view.outputLines().size(), 1);
			QCOMPARE(view.outputLines().constFirst(), wrappedLine);

			MiniWindow &dock = appendTestMiniWindow(QStringLiteral("dock"), QRect(0, 0, 120, 140), 0,
			                                        QColor(20, 20, 20, 200), false);
			QCOMPARE(runtimeForTest()->windowPosition(dock.name, dock.location.x(), dock.location.y(), 6,
			                                          dock.flags),
			         eOK);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_visual_row_count").toInt(), 3);
			QTRY_COMPARE(view.outputLines().size(), 1);
			QCOMPARE(view.outputLines().constFirst(), wrappedLine);

			QCOMPARE(runtimeForTest()->windowResize(dock.name, 220, dock.height,
			                                        MiniWindowUtils::colorToRef(dock.background)),
			         eOK);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_visual_row_count").toInt(), 3);
			QTRY_COMPARE(view.outputLines().size(), 1);
			QCOMPARE(view.outputLines().constFirst(), wrappedLine);
			resetTestState();
		}

		void miniWindowReservationDoesNotApplyViewportClipMargins()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("80"));

			WorldView view;
			view.resize(900, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const int viewportWidthBefore = browser->viewport() ? browser->viewport()->width() : 0;
			QVERIFY(viewportWidthBefore > 0);

			MiniWindow &dock = appendTestMiniWindow(QStringLiteral("dock-clip"), QRect(0, 0, 150, 140), 0,
			                                        QColor(20, 20, 20, 200), false);
			QCOMPARE(runtimeForTest()->windowPosition(dock.name, dock.location.x(), dock.location.y(), 6,
			                                          dock.flags),
			         eOK);
			QCoreApplication::processEvents();

			browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const int viewportWidthAfter = browser->viewport() ? browser->viewport()->width() : 0;
			QCOMPARE(viewportWidthAfter, viewportWidthBefore);
			resetTestState();
		}

		void inputWrapMarginsRecomputeWhenInputAreaIsResized()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("20"));

			WorldView view;
			view.resize(1600, 480);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			QVERIFY(input->viewport());
			const int initialViewportWidth = input->viewport()->width();
			QVERIFY(initialViewportWidth > 200);

			view.resize(340, 480);
			QCoreApplication::processEvents();

			const int resizedInputWidth    = input->width();
			const int resizedViewportWidth = input->viewport()->width();
			QVERIFY(resizedInputWidth > 0);
			QVERIFY2(resizedViewportWidth > (resizedInputWidth / 4),
			         "Input viewport collapsed after resize with wrap_input enabled.");

			resetTestState();
		}

		void inputWrapDisabledStillUsesWidgetWidthWrap()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("pixel_offset"), QStringLiteral("8"));

			WorldView view;
			view.resize(700, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			QCOMPARE(input->lineWrapMode(), QPlainTextEdit::WidgetWidth);
			QCOMPARE(input->wordWrapMode(), QTextOption::WrapAtWordBoundaryOrAnywhere);

			resetTestState();
		}

		/**
		 * @brief Covers capped sizing and caret navigation for explicit and wrapped command rows.
		 */
		void autoResizeCommandWindowBoundedCounting_data()
		{
			QTest::addColumn<QString>("command");
			QTest::addColumn<int>("expectedLines");
			QTest::addColumn<bool>("partialRecall");
			for (const bool partial : {false, true})
			{
				const char *recall = partial ? "partial" : "full";
				for (const int lines : {2, 3, 4, 1000})
					QTest::addRow("%s-explicit-%d", recall, lines)
					    << QStringLiteral("entry\n").repeated(lines - 1) + QStringLiteral("last")
					    << qMin(lines, 3) << partial;
				QTest::addRow("%s-wrapped-single", recall)
				    << QStringLiteral("segment ").repeated(100) << 3 << partial;
				QTest::addRow("%s-wrapped-multiple", recall)
				    << QStringLiteral("segment ").repeated(100) + QStringLiteral("\nlast") << 3 << partial;
				QTest::addRow("%s-trailing-blank", recall) << QStringLiteral("entry\n\n\n") << 3 << partial;
			}
		}

		/**
		 * @brief Preserves capped height, recall state and caret visibility through queued sizing updates.
		 */
		void autoResizeCommandWindowBoundedCounting()
		{
			QFETCH(QString, command);
			QFETCH(int, expectedLines);
			QFETCH(bool, partialRecall);
			resetTestState();
			const ScopedTestStateReset cleanup;
			WorldView                  view;
			QVERIFY(prepareHistoryArrowView(view, partialRecall));
			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("3"));
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();
			QPlainTextEdit *const input        = view.inputEditor();
			const int             singleHeight = input->height();
			const int             expectedHeight =
			    singleHeight + (expectedLines - 1) * input->fontMetrics().lineSpacing();
			view.setInputText(command, true);
			QTRY_COMPARE(input->height(), expectedHeight);
			QTRY_VERIFY(input->viewport()->rect().intersects(input->cursorRect()));
			const int   revision     = input->document()->revision();
			const int   historyIndex = view.m_historyIndex;
			const int   partialIndex = view.m_partialIndex;
			QTextCursor cursor(input->document());
			cursor.setPosition(1);
			input->setTextCursor(cursor);
			QTextCursor expected = cursor;
			QVERIFY(expected.movePosition(QTextCursor::Down));
			QTest::keyClick(input, Qt::Key_Down);
			QCOMPARE(input->textCursor().position(), expected.position());
			QCoreApplication::processEvents();
			QCOMPARE(input->height(), expectedHeight);
			QCOMPARE(input->document()->revision(), revision);
			QCOMPARE(view.m_historyIndex, historyIndex);
			QCOMPARE(view.m_partialIndex, partialIndex);
			QCOMPARE(view.inputText(), command);
			QTRY_VERIFY(input->viewport()->rect().intersects(input->cursorRect()));
			QTest::keySequence(input, QKeySequence::MoveToEndOfDocument);
			QTRY_VERIFY(input->textCursor().atEnd());
			QTRY_VERIFY(input->viewport()->rect().intersects(input->cursorRect()));
			QCOMPARE(input->height(), expectedHeight);
			view.setInputText(QStringLiteral("short"), true);
			QTRY_COMPARE(input->height(), singleHeight);
			QCOMPARE(input->verticalScrollBar()->value(), input->verticalScrollBar()->minimum());
		}

		void autoResizeCommandWindowUsesWrappedVisualLines()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("6"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			const int singleHeight = input->height();
			QVERIFY(singleHeight > 0);

			view.setInputText(QStringLiteral("word ").repeated(180), true);
			QCoreApplication::processEvents();

			QTRY_VERIFY2(input->height() > singleHeight,
			             "Auto-resize should grow for one long wrapped line.");

			resetTestState();
		}

		void autoResizeCommandWindowReflowsOnInputResize()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("50"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(340, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			const QString text = QStringLiteral("word ").repeated(120);
			view.setInputText(text, true);
			QCoreApplication::processEvents();

			const int narrowHeight = input->height();
			QVERIFY(narrowHeight > 0);

			view.resize(980, 420);
			QCoreApplication::processEvents();

			QTRY_VERIFY2(
			    input->height() < narrowHeight,
			    "Auto-resize height should shrink when input width increases and wrapping decreases.");
			const int bottomGap = input->viewport()->rect().bottom() - input->cursorRect().bottom();
			QVERIFY2(bottomGap <= input->fontMetrics().lineSpacing(),
			         "After resize reflow, active wrapped line should stay near the bottom edge.");

			resetTestState();
		}

		void defaultInputSplitterSizingRepairsPoisonedPreShowState()
		{
			resetTestState();

			WorldView view;
			view.resize(420, 420);

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			auto *inputSplitter = qobject_cast<QSplitter *>(input->parentWidget());
			QVERIFY(inputSplitter);

			inputSplitter->setSizes(QList<int>() << 0 << 1000);

			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QTRY_VERIFY(inputSplitter->sizes().size() >= 2);
			const QList<int> sizes = inputSplitter->sizes();
			QVERIFY2(sizes.at(0) > 0, "Output pane should recover from poisoned pre-show splitter sizes.");
			QVERIFY2(sizes.at(1) > 0, "Input pane should keep a positive height after startup sizing.");
			QVERIFY2(qAbs(sizes.at(1) - input->height()) <= 2,
			         "Startup default input sizing should synchronize splitter/input heights.");

			resetTestState();
		}

		void enablingAutoResizeCompactsInputPaneWithoutBottomDeadSpace()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("0"));

			WorldView view;
			view.resize(420, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			auto *inputSplitter = qobject_cast<QSplitter *>(input->parentWidget());
			QVERIFY(inputSplitter);
			QVERIFY(inputSplitter->sizes().size() >= 2);

			const int expandedInputHeight = qMax(input->height() * 4, 140);
			QCOMPARE(view.setCommandWindowHeight(expandedInputHeight), eOK);
			QCoreApplication::processEvents();

			const QList<int> sizesBeforeToggle = inputSplitter->sizes();
			QVERIFY(sizesBeforeToggle.size() >= 2);
			QVERIFY2(sizesBeforeToggle.at(1) >= qMax(expandedInputHeight - 4, 100),
			         "Precondition failed: command pane did not expand before auto-resize toggle.");

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("20"));
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QTRY_VERIFY(inputSplitter->sizes().size() >= 2);
			const QList<int> sizesAfterToggle = inputSplitter->sizes();
			QVERIFY2(qAbs(sizesAfterToggle.at(1) - input->height()) <= 2,
			         "Auto-resize should compact splitter input pane to the actual input widget height.");
			QVERIFY2(sizesAfterToggle.at(1) + 20 < sizesBeforeToggle.at(1),
			         "Auto-resize should reduce command pane height from the pre-toggle expanded size.");
			QVERIFY2(sizesAfterToggle.at(0) > sizesBeforeToggle.at(0),
			         "Space released by one-line auto-resize should be returned to world output pane.");

			resetTestState();
		}

		void autoResizePolicyChangeReappliesWithoutInputEdit()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("20"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(340, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			const int singleHeight = input->height();
			QVERIFY(singleHeight > 0);

			const QString longWrapped =
			    QStringLiteral("policy-check ") + QStringLiteral("word ").repeated(220);
			view.setInputText(longWrapped, true);
			QCoreApplication::processEvents();
			QTRY_VERIFY(input->height() > singleHeight);
			const int expandedHeight = input->height();

			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("1"));
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();
			QTRY_VERIFY2(input->height() < expandedHeight,
			             "Reducing auto-resize maximum lines should shrink input without any text edit.");
			QCOMPARE(input->height(), singleHeight);

			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("20"));
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();
			QTRY_VERIFY2(
			    input->height() > singleHeight,
			    "Increasing auto-resize maximum lines should re-expand input without any text edit.");

			resetTestState();
		}

		void pasteIntoInputKeepsCursorVisibleWithAutoResize()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("6"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());
			const int singleHeight = input->height();
			QVERIFY(singleHeight > 0);

			const QString pasted = QStringLiteral("paste ") + QStringLiteral("word ").repeated(120);
			QGuiApplication::clipboard()->setText(pasted);
			QTest::keySequence(input, QKeySequence::Paste);
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), pasted);
			QCOMPARE(input->textCursor().position(), boundedSizeToInt(pasted.size()));
			QTRY_VERIFY2(input->height() > singleHeight,
			             "Auto-resize should grow after paste when wrapped content expands.");
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect()),
			         "Input cursor should remain visible after paste with auto-resize enabled.");
			const int bottomGap = input->viewport()->rect().bottom() - input->cursorRect().bottom();
			QVERIFY2(bottomGap <= input->fontMetrics().lineSpacing(),
			         "Wrapped input should keep the active line near the bottom edge.");

			QTest::keyClicks(input, QStringLiteral(" tail"));
			QCoreApplication::processEvents();
			QCOMPARE(input->textCursor().position(), boundedSizeToInt(pasted.size() + 5));
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect()),
			         "Input cursor should stay visible while typing after large paste.");
			const int bottomGapAfterTyping =
			    input->viewport()->rect().bottom() - input->cursorRect().bottom();
			QVERIFY2(bottomGapAfterTyping <= input->fontMetrics().lineSpacing(),
			         "Typing after paste should keep the active line near the bottom edge.");

			resetTestState();
		}

		void multilinePasteAutoResizeKeepsExpectedHeightProgression()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("20"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			const int singleHeight = input->height();
			QVERIFY(singleHeight > 0);

			const QString multilineNoTrailingBlank =
			    QStringLiteral("The automated test verifies command input auto-resize behavior with wrapped "
				               "multiline text content\n and a continuation line that starts with a space.");

			QGuiApplication::clipboard()->setText(multilineNoTrailingBlank);
			QTest::keySequence(input, QKeySequence::Paste);
			QCoreApplication::processEvents();

			const int heightWithoutTrailingBlank = input->height();
			QTRY_VERIFY2(heightWithoutTrailingBlank > singleHeight,
			             "Two-line multiline paste should expand command input height.");
			QCOMPARE(view.inputText(), multilineNoTrailingBlank);
			QTextCursor firstLineCursor(input->document());
			firstLineCursor.movePosition(QTextCursor::Start);
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect(firstLineCursor)),
			         "First line should remain visible after multiline paste.");

			view.setInputText(QString(), true);
			QCoreApplication::processEvents();
			QCOMPARE(input->height(), singleHeight);

			const QString multilineWithTrailingBlank = multilineNoTrailingBlank + QStringLiteral("\n\n");
			QGuiApplication::clipboard()->setText(multilineWithTrailingBlank);
			QTest::keySequence(input, QKeySequence::Paste);
			QCoreApplication::processEvents();

			const int heightWithTrailingBlank = input->height();
			QTRY_VERIFY2(heightWithTrailingBlank >= heightWithoutTrailingBlank,
			             "Adding a trailing blank line should not shrink auto-resized input height.");
			QCOMPARE(view.inputText(), multilineWithTrailingBlank);
			firstLineCursor = QTextCursor(input->document());
			firstLineCursor.movePosition(QTextCursor::Start);
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect(firstLineCursor)),
			         "First line should remain visible after multiline paste with trailing blank line.");
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect()),
			         "Input caret should remain visible after multiline paste with trailing blank line.");

			const QPoint clickPoint(input->viewport()->rect().center().x(),
			                        input->viewport()->rect().bottom() - 2);
			QTest::mouseClick(input->viewport(), Qt::LeftButton, Qt::NoModifier, clickPoint);
			QCoreApplication::processEvents();
			firstLineCursor = QTextCursor(input->document());
			firstLineCursor.movePosition(QTextCursor::Start);
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect(firstLineCursor)),
			         "First line should remain visible after mouse click in command input.");

			resetTestState();
		}

		void multilineMergeSplitSequenceKeepsTopLineVisible()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("20"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			const int singleHeight = input->height();
			QVERIFY(singleHeight > 0);

			const QString multilineNoTrailingBlank =
			    QStringLiteral("The automated test verifies command input auto-resize behavior with wrapped "
				               "multiline text content\n and a continuation line that starts with a space.");

			QGuiApplication::clipboard()->setText(multilineNoTrailingBlank);
			for (int iteration = 0; iteration < 20; ++iteration)
			{
				view.setInputText(QString(), true);
				QCoreApplication::processEvents();
				QTest::keySequence(input, QKeySequence::Paste);
				QCoreApplication::processEvents();

				QTRY_VERIFY(input->height() > singleHeight);
				QCOMPARE(input->document()->blockCount(), 2);

				QTextCursor cursor = input->textCursor();
				cursor.movePosition(QTextCursor::End);
				input->setTextCursor(cursor);
				QCoreApplication::processEvents();

				QTest::keyClick(input, Qt::Key_Home);
				QTest::keyClick(input, Qt::Key_Backspace);
				QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
				if (input->document()->blockCount() == 1)
					input->insertPlainText(QStringLiteral("\n"));
				QTest::keyClick(input, Qt::Key_End);
				QCoreApplication::processEvents();

				QCOMPARE(input->document()->blockCount(), 2);
				QTRY_VERIFY2(
				    input->height() > singleHeight,
				    "Input should remain in multiline auto-resized height after merge/split sequence.");
				if (QScrollBar *bar = input->verticalScrollBar())
					QTRY_COMPARE(bar->value(), bar->minimum());
				QTextCursor firstLineCursor(input->document());
				firstLineCursor.movePosition(QTextCursor::Start);
				QVERIFY2(input->viewport()->rect().intersects(input->cursorRect(firstLineCursor)),
				         "First line should remain visible after Home/Backspace/Shift+Enter/End sequence.");
			}

			resetTestState();
		}

		void pasteHomeBackspaceSequenceKeepsInputCaretVisibleWithAutoResize()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("8"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			const QString pasted = QStringLiteral("first ") + QStringLiteral("word ").repeated(48) +
			                       QStringLiteral("\nsecond ") + QStringLiteral("word ").repeated(44) +
			                       QStringLiteral("\nthird line");
			QGuiApplication::clipboard()->setText(pasted);

			auto assertCaretVisible = [input]
			{
				const QRect cursorRect = input->cursorRect();
				QVERIFY2(cursorRect.isValid(), "Input cursor rectangle should remain valid.");
				QVERIFY2(cursorRect.height() > 0, "Input cursor rectangle should have positive height.");
				QVERIFY2(input->viewport()->rect().intersects(cursorRect),
				         "Input caret should remain visible inside viewport.");
			};

			for (int i = 0; i < 25; ++i)
			{
				view.setInputText(QString(), true);
				QCoreApplication::processEvents();

				QTest::keySequence(input, QKeySequence::Paste);
				QCoreApplication::processEvents();
				QCOMPARE(view.inputText(), pasted);
				assertCaretVisible();

				QTest::keyClick(input, Qt::Key_Home);
				QCoreApplication::processEvents();
				assertCaretVisible();

				QTest::keyClick(input, Qt::Key_Backspace);
				QCoreApplication::processEvents();
				assertCaretVisible();
			}

			resetTestState();
		}

		void multilinePasteCrossLineLeftAndMergeKeepsInputViewportStable()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("8"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());
			const int singleHeight = input->height();
			QVERIFY(singleHeight > 0);

			const QString pasted = QStringLiteral("first ") + QStringLiteral("word ").repeated(44) +
			                       QStringLiteral("\nsecond ") + QStringLiteral("word ").repeated(40) +
			                       QStringLiteral("\nthird ") + QStringLiteral("word ").repeated(36);
			QGuiApplication::clipboard()->setText(pasted);

			auto assertCaretVisible = [input]
			{
				const QRect cursorRect = input->cursorRect();
				QVERIFY2(cursorRect.isValid(), "Input cursor rectangle should remain valid.");
				QVERIFY2(cursorRect.height() > 0, "Input cursor rectangle should have positive height.");
				QVERIFY2(input->viewport()->rect().intersects(cursorRect),
				         "Input caret should remain visible inside viewport.");
			};

			for (int i = 0; i < 40; ++i)
			{
				view.setInputText(QString(), true);
				QCoreApplication::processEvents();

				QTest::keySequence(input, QKeySequence::Paste);
				QCoreApplication::processEvents();
				QCOMPARE(view.inputText(), pasted);
				QTRY_VERIFY2(input->height() > singleHeight,
				             "Auto-resize should grow after multiline paste.");
				assertCaretVisible();

				QTextCursor cursor = input->textCursor();
				cursor.movePosition(QTextCursor::End);
				input->setTextCursor(cursor);
				QCoreApplication::processEvents();
				assertCaretVisible();

				QTest::keyClick(input, Qt::Key_Home);
				QCoreApplication::processEvents();
				assertCaretVisible();
				const int homePosition = input->textCursor().position();

				QTest::keyClick(input, Qt::Key_Left);
				QCoreApplication::processEvents();
				assertCaretVisible();
				QVERIFY2(input->textCursor().position() < homePosition,
				         "Left at line start should move caret to previous line.");

				QTextCursor mergeCursor = input->textCursor();
				mergeCursor.movePosition(QTextCursor::End);
				mergeCursor.movePosition(QTextCursor::StartOfBlock);
				input->setTextCursor(mergeCursor);
				QCoreApplication::processEvents();
				assertCaretVisible();
				const int blockCountBeforeMerge = input->document()->blockCount();
				QVERIFY(blockCountBeforeMerge >= 3);

				QTest::keyClick(input, Qt::Key_Backspace);
				QCoreApplication::processEvents();
				assertCaretVisible();
				QCOMPARE(input->document()->blockCount(), blockCountBeforeMerge - 1);
				QCOMPARE(view.inputText().size(), boundedSizeToInt(pasted.size()) - 1);
			}

			resetTestState();
		}

		void pasteIntoInputPreservesTrailingNewlineFromClipboard()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("6"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(420, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			const QString pastedWithTrailingNewline = QStringLiteral("say test line\n");
			QGuiApplication::clipboard()->setText(pastedWithTrailingNewline);
			QTest::keySequence(input, QKeySequence::Paste);
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), pastedWithTrailingNewline);
			QCOMPARE(input->textCursor().position(), boundedSizeToInt(pastedWithTrailingNewline.size()));

			resetTestState();
		}

		void pasteIntoInputEmptyClipboardDoesNothing()
		{
			resetTestState();

			WorldView view;
			view.resize(420, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			view.setInputText(QStringLiteral("say north"), true);
			QCoreApplication::processEvents();

			QGuiApplication::clipboard()->setText(QString());
			QTest::keySequence(input, QKeySequence::Paste);
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), QStringLiteral("say north"));
			QCOMPARE(input->textCursor().position(), boundedSizeToInt(QStringLiteral("say north").size()));

			resetTestState();
		}

		void autoResizeCommandWindowDoesNotAddExtraLineForTrailingWhitespaceWrap()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("12"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(380, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());

			const QString trailingSpaceWrappedText = QStringLiteral("word ").repeated(85);
			view.setInputText(trailingSpaceWrappedText, true);
			QCoreApplication::processEvents();

			const int bottomGap = input->viewport()->rect().bottom() - input->cursorRect().bottom();
			QVERIFY2(bottomGap <= input->fontMetrics().lineSpacing(),
			         "Trailing whitespace wrap should not allocate an extra visual line below the cursor.");

			resetTestState();
		}

		void programmaticInputClearResetsAutoResizeAndKeepsCaretVisible()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("6"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("auto_repeat"), QStringLiteral("0"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus(Qt::OtherFocusReason);
			QTRY_VERIFY(input->hasFocus());
			const int singleHeight = input->height();
			QVERIFY(singleHeight > 0);

			view.setInputText(QStringLiteral("word ").repeated(120), true);
			QCoreApplication::processEvents();
			QTRY_VERIFY(input->height() > singleHeight);

			const QString pushed = view.pushCommand();
			QCOMPARE(pushed, QStringLiteral("word ").repeated(120));
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), QString());
			QCOMPARE(input->height(), singleHeight);
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect()),
			         "Programmatic push-command clear should leave caret visible.");

			view.setInputText(QStringLiteral("word ").repeated(120), true);
			QCoreApplication::processEvents();
			QTRY_VERIFY(input->height() > singleHeight);

			view.sendCommandFromHistory(QStringLiteral("north"));
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), QString());
			QCOMPARE(input->height(), singleHeight);
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect()),
			         "History-send clear should leave caret visible.");

			resetTestState();
		}

		void commandSelectionKeepsCaretVisibleForWrappedInput()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("auto_resize_command_window"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_minimum_lines"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_resize_maximum_lines"), QStringLiteral("2"));
			setTestWorldAttribute(QStringLiteral("wrap_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(360, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);

			const QString wrapped = QStringLiteral("word ").repeated(200);
			view.setInputText(wrapped, true);
			QCoreApplication::processEvents();
			QTRY_VERIFY(input->height() > 0);

			QCOMPARE(view.setCommandSelection(1, 1), eOK);
			QCoreApplication::processEvents();

			QCOMPARE(input->textCursor().anchor(), 0);
			QCOMPARE(input->textCursor().position(), 1);
			QVERIFY2(input->viewport()->rect().intersects(input->cursorRect()),
			         "SetCommandSelection should keep the caret in view.");

			resetTestState();
		}

		/** @brief Verifies queued miniwindow effects retain layout work while visual-only work skips it. */
		void miniWindowPresentationEffectsAccumulateAndGateLayoutWork()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			view.m_wrapMarginReservationCacheKey.reset();
			view.onMiniWindowsChanged(MiniWindowChangeEffect::Visual);
			QVERIFY(view.m_wrapMarginUpdateQueued);
			QVERIFY(view.m_pendingMiniWindowPresentationEffects.testFlag(MiniWindowChangeEffect::Visual));
			QCoreApplication::processEvents();
			QVERIFY(!view.m_wrapMarginUpdateQueued);
			QVERIFY(!view.m_wrapMarginReservationCacheKey);

			view.onMiniWindowsChanged(MiniWindowChangeEffect::Visual);
			view.onMiniWindowsChanged(MiniWindowChangeEffect::Layout);
			QVERIFY(view.m_pendingMiniWindowPresentationEffects.testFlag(MiniWindowChangeEffect::Visual));
			QVERIFY(view.m_pendingMiniWindowPresentationEffects.testFlag(MiniWindowChangeEffect::Layout));
			QCoreApplication::processEvents();
			QVERIFY(!view.m_wrapMarginUpdateQueued);
			QVERIFY(view.m_pendingMiniWindowPresentationEffects == MiniWindowChangeEffects{});
			QVERIFY(view.m_wrapMarginReservationCacheKey);

			resetTestState();
		}

		void textRectangleOutsideFillDoesNotCoverUnderlayMiniWindows()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			g_textRectangle.left              = 220;
			g_textRectangle.top               = 120;
			g_textRectangle.right             = 700;
			g_textRectangle.bottom            = 440;
			g_textRectangle.borderOffset      = 0;
			g_textRectangle.borderWidth       = 0;
			g_textRectangle.outsideFillStyle  = 0;        // solid
			g_textRectangle.outsideFillColour = 0x00FF00; // green (COLORREF)
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();

			constexpr QColor underlayColour(255, 0, 255, 255);
			appendTestMiniWindow(QStringLiteral("underlay-miniw"), QRect(24, 24, 40, 40),
			                     kMiniWindowDrawUnderneath, underlayColour);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			outputStack->update();
			QCoreApplication::processEvents();

			const QImage image = outputStack->grab().toImage();
			QVERIFY(!image.isNull());
			constexpr QPoint samplePoint(40, 40);
			QVERIFY(image.rect().contains(samplePoint));
			const QColor sample = image.pixelColor(samplePoint);
			QVERIFY2(colorsMatchExactly(sample, underlayColour),
			         "TextRectangle outside fill obscured an underneath miniwindow.");

			resetTestState();
		}

		void textRectangleRepaintsDirtyPixelsOutsideCurrentUnderlayBounds()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QVERIFY(outputStack->width() > 400);
			QVERIFY(outputStack->height() > 300);

			g_textRectangle.left              = 40;
			g_textRectangle.top               = 40;
			g_textRectangle.right             = outputStack->width() / 2;
			g_textRectangle.bottom            = outputStack->height() / 2;
			g_textRectangle.borderOffset      = 5;
			g_textRectangle.borderWidth       = 2;
			g_textRectangle.borderColour      = 0x00FFFFFF;
			g_textRectangle.outsideFillStyle  = 0;
			g_textRectangle.outsideFillColour = 0x00334455;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();

			appendTestMiniWindow(QStringLiteral("current-underlay"), QRect(35, 35, 180, 120),
			                     kMiniWindowDrawUnderneath | kMiniWindowAbsoluteLocation, QColor(Qt::black));
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QRect staleDirtyRect(outputStack->width() - 80, outputStack->height() - 80, 40, 40);
			QVERIFY(outputStack->rect().contains(staleDirtyRect));
			QVERIFY(!view.outputTextRectangleUnreserved().intersects(staleDirtyRect));

			constexpr QColor staleColour(255, 0, 255);
			QImage           image(outputStack->size(), QImage::Format_ARGB32);
			image.fill(staleColour);
			{
				QPainter painter(&image);
				view.paintNativeOutputBackground(&painter, QRegion(staleDirtyRect));
			}

			const QColor expected = MiniWindowUtils::colorFromRef(g_textRectangle.outsideFillColour);
			for (int y = staleDirtyRect.top(); y <= staleDirtyRect.bottom(); ++y)
			{
				for (int x = staleDirtyRect.left(); x <= staleDirtyRect.right(); ++x)
					QCOMPARE(image.pixelColor(x, y), expected);
			}

			resetTestState();
		}

		void patternedTextRectangleBorderColourChangeInvalidatesOutsideFill()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QVERIFY(outputStack->width() > 400);
			QVERIFY(outputStack->height() > 300);

			WorldRuntime::TextRectangleSettings previousSettings;
			previousSettings.left              = 100;
			previousSettings.top               = 80;
			previousSettings.right             = 400;
			previousSettings.bottom            = 300;
			previousSettings.borderOffset      = 4;
			previousSettings.borderWidth       = 2;
			previousSettings.borderColour      = 0x000000FF;
			previousSettings.outsideFillStyle  = 2;
			previousSettings.outsideFillColour = 0x00000000;
			auto currentSettings               = previousSettings;
			currentSettings.borderColour       = 0x00FF0000;

			const QRegion dirtyRegion =
			    view.textRectangleChangeDirtyRegion(previousSettings, currentSettings);
			QVERIFY(dirtyRegion == QRegion(outputStack->rect()));

			resetTestState();
		}

		void textRectangleGeometryChangeInvalidatesOldAndNewFrames()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QVERIFY(outputStack->width() > 650);
			QVERIFY(outputStack->height() > 400);

			WorldRuntime::TextRectangleSettings previousSettings;
			previousSettings.left              = 60;
			previousSettings.top               = 60;
			previousSettings.right             = 280;
			previousSettings.bottom            = 220;
			previousSettings.borderOffset      = 4;
			previousSettings.borderWidth       = 2;
			previousSettings.borderColour      = 0x000000FF;
			previousSettings.outsideFillStyle  = 0;
			previousSettings.outsideFillColour = 0x00FF00FF;
			auto currentSettings               = previousSettings;
			currentSettings.left               = 360;
			currentSettings.top                = 120;
			currentSettings.right              = 600;
			currentSettings.bottom             = 320;

			const QRegion dirtyRegion =
			    view.textRectangleChangeDirtyRegion(previousSettings, currentSettings);
			QVERIFY(dirtyRegion.contains(QPoint(previousSettings.left, previousSettings.top)));
			QVERIFY(dirtyRegion.contains(QPoint(currentSettings.right, currentSettings.bottom)));
			QVERIFY(!dirtyRegion.contains(outputStack->rect().bottomRight()));
			QVERIFY(dirtyRegion != QRegion(outputStack->rect()));

			resetTestState();
		}

		void textRectangleStaticScrollDamageOnlyIncludesPixelsInsidePane()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			g_textRectangle.left              = 70;
			g_textRectangle.top               = 60;
			g_textRectangle.right             = 480;
			g_textRectangle.bottom            = 340;
			g_textRectangle.borderOffset      = 0;
			g_textRectangle.borderWidth       = 3;
			g_textRectangle.borderColour      = 0x000000FF;
			g_textRectangle.outsideFillStyle  = 0;
			g_textRectangle.outsideFillColour = 0x00334455;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();

			const QRect paneRect = view.outputTextRectangleUnreserved();
			QVERIFY(paneRect.width() > 300);
			QVERIFY(paneRect.height() > 200);

			const QRegion edgeDamage = view.textRectangleCompatibilityRegionWithin(paneRect);
			QVERIFY(edgeDamage.contains(paneRect.topLeft()));
			QVERIFY(edgeDamage.contains(paneRect.bottomRight()));
			QVERIFY(!edgeDamage.contains(paneRect.center()));
			QVERIFY(edgeDamage.boundingRect() == paneRect);
			QVERIFY(edgeDamage.rectCount() <= 4);

			g_textRectangle.borderOffset = 5;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();
			QVERIFY(
			    view.textRectangleCompatibilityRegionWithin(view.outputTextRectangleUnreserved()).isEmpty());

			resetTestState();
		}

		/** @brief Keeps explicit background damage bounded while a scroll copy is pending. */
		void textRectangleBackgroundPaintClearsOnlyRequestedDamage()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			g_textRectangle.left              = 70;
			g_textRectangle.top               = 60;
			g_textRectangle.right             = 480;
			g_textRectangle.bottom            = 340;
			g_textRectangle.borderOffset      = 0;
			g_textRectangle.borderWidth       = 2;
			g_textRectangle.borderColour      = 0x000000FF;
			g_textRectangle.outsideFillStyle  = 0;
			g_textRectangle.outsideFillColour = 0x00334455;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			const QRect paneRect = view.outputTextRectangleUnreserved();
			QVERIFY(paneRect.width() > 300);
			QVERIFY(paneRect.height() > 200);

			constexpr int kExposedHeight = 8;
			const QRect exposedRect(paneRect.left(), paneRect.bottom() - kExposedHeight + 1, paneRect.width(),
			                        kExposedHeight);
			const QRegion staticDamage     = view.textRectangleCompatibilityRegionWithin(paneRect);
			const QRegion backgroundRegion = QRegion(exposedRect).united(staticDamage);
			QVERIFY(backgroundRegion != QRegion(paneRect));
			const QRect scrollContentRect(paneRect.center() - QPoint(10, 10), QSize(20, 20));
			QVERIFY(paneRect.contains(scrollContentRect));
			QVERIFY(!backgroundRegion.intersects(scrollContentRect));
			const QRegion scrollRepaintRegion = backgroundRegion.united(QRegion(scrollContentRect));
			const QRect   independentUpdateRect(8, 8, 12, 12);
			QVERIFY(outputStack->rect().contains(independentUpdateRect));
			QVERIFY(!scrollRepaintRegion.intersects(independentUpdateRect));

			view.m_outputBackground                    = QColor(12, 34, 56);
			view.m_miniWindowPaintBoundsValid          = true;
			view.m_nativeOutputScrollBlitPending       = true;
			view.m_nativeOutputScrollBlitRepaintRegion = scrollRepaintRegion;

			constexpr QColor sentinel(255, 0, 255);
			QImage           image(outputStack->size(), QImage::Format_ARGB32);
			image.fill(sentinel);
			{
				QPainter painter(&image);
				view.paintNativeOutputBackground(&painter,
				                                 backgroundRegion.united(QRegion(independentUpdateRect)));
			}

			const QPoint untouchedPoint = paneRect.center();
			const QPoint exposedPoint(paneRect.center().x(), exposedRect.top());
			const QPoint borderPoint(paneRect.center().x(), paneRect.top());
			QCOMPARE(image.pixelColor(untouchedPoint), sentinel);
			QCOMPARE(image.pixelColor(exposedPoint), view.m_outputBackground);
			QCOMPARE(image.pixelColor(borderPoint),
			         MiniWindowUtils::colorFromRef(g_textRectangle.borderColour));
			QCOMPARE(image.pixelColor(independentUpdateRect.center()),
			         MiniWindowUtils::colorFromRef(g_textRectangle.outsideFillColour));
			QCOMPARE(image.pixelColor(scrollContentRect.center()), sentinel);

			view.requestNativeOutputRepaintRegion(QRegion(scrollContentRect));
			QVERIFY(view.m_nativeOutputScrollBlitPending);
			QCOMPARE(view.m_nativeOutputScrollBlitRepaintRegion, scrollRepaintRegion);
			{
				QPainter painter(&image);
				view.paintNativeOutputBackground(&painter, QRegion(scrollContentRect));
			}
			QCOMPARE(image.pixelColor(scrollContentRect.center()), view.m_outputBackground);

			resetTestState();
		}

		/** @brief Retires empty ingress without synthesizing presentation, then releases a partial prompt. */
		void emptyIncomingChunksDoNotRequestPresentation()
		{
			WorldRuntime          runtime;
			WorldCommandProcessor processor;
			WorldView             view;
			processor.setRuntime(&runtime);
			processor.setView(&view);
			runtime.setCommandProcessor(&processor);
			view.setRuntime(&runtime);
			const auto detach = qScopeGuard(
			    [&]
			    {
				    view.setRuntime(nullptr);
				    runtime.setCommandProcessor(nullptr);
				    processor.setView(nullptr);
				    processor.setRuntime(nullptr);
			    });
			connect(&runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			        &WorldCommandProcessor::onIncomingStyledLineReceived);
			connect(&runtime, &WorldRuntime::incomingStyledLinePartialReceived, &processor,
			        &WorldCommandProcessor::onIncomingStyledLinePartialReceived);
			view.resize(640, 320);
			view.show();
			runtime.addLine(QStringLiteral("seed"), WorldRuntime::LineOutput, true);
			auto *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QTRY_COMPARE(canvas->property("qmud_native_plain_tail_lines").toStringList(),
			             QStringList{QStringLiteral("seed")});
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			const int  redraws = runtime.outputWindowRedrawCount();
			QSignalSpy ready(&runtime, &WorldRuntime::incomingPresentationReady);
			QByteArray nop;
			nop.append(static_cast<char>(0xFF));
			nop.append(static_cast<char>(0xF1));
			for (int i = 0; i < 10; ++i)
			{
				runtime.receiveRawData(nop);
				QVERIFY(!view.m_nativeRuntimeOutputPresentationQueued);
				QCOMPARE(view.m_pendingSemanticOutputRepaint, WorldView::SemanticOutputRepaint::None);
				QVERIFY(!view.m_drawViewportNotificationPending);
			}
			QCOMPARE(ready.count(), qsizetype{10});
			for (const auto &arguments : ready)
				QCOMPARE(arguments, (QList<QVariant>{false, false, false}));
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCOMPARE(runtime.outputWindowRedrawCount(), redraws);
			view.requestDrawOutputWindowNotification();
			QVERIFY(view.m_drawNotifyQueued);
			runtime.receiveRawData(nop);
			QVERIFY(!view.m_nativeRuntimeOutputPresentationQueued);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCOMPARE(runtime.outputWindowRedrawCount(), redraws + 1);
			QVERIFY(!view.m_drawViewportNotificationPending);
			runtime.receiveRawData(nop);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCOMPARE(runtime.outputWindowRedrawCount(), redraws + 1);
			runtime.setWorldAttribute(QStringLiteral("utf_8"), QStringLiteral("1"));
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			const int beforePrompt = runtime.outputWindowRedrawCount();
			runtime.receiveRawData(QByteArray::fromHex("e2"));
			QVERIFY(!view.m_nativeRuntimeOutputPresentationQueued);
			runtime.receiveRawData(QByteArray::fromHex("82"));
			QVERIFY(!view.m_nativeRuntimeOutputPresentationQueued);
			QCOMPARE(runtime.outputWindowRedrawCount(), beforePrompt);
			runtime.receiveRawData(QByteArray::fromHex("ac"));
			QTRY_COMPARE(canvas->property("qmud_native_plain_tail_lines").toStringList(),
			             (QStringList{QStringLiteral("seed"), QString::fromUtf8("€")}));
			QCOMPARE(runtime.outputWindowRedrawCount(), beforePrompt + 1);
		}

		/** @brief Supplies capped-buffer and pending-paint interleavings for incoming scroll reuse. */
		void nativeOutputScrollBlitCoalescesCompletedIncomingBatches_data()
		{
			QTest::addColumn<bool>("capped");
			QTest::addColumn<bool>("pendingCopy");
			QTest::newRow("growing") << false << false;
			QTest::newRow("capped") << true << false;
			QTest::newRow("growing-pending-copy") << false << true;
			QTest::newRow("capped-pending-copy") << true << true;
		}

		/** @brief Reuses pixels across completed incoming batches and independent observer presentation. */
		void nativeOutputScrollBlitCoalescesCompletedIncomingBatches()
		{
			QFETCH(bool, capped);
			QFETCH(bool, pendingCopy);
			WorldRuntime          runtime;
			WorldCommandProcessor processor;
			WorldView             view;
			WorldView             observer;
			runtime.setWorldAttribute(QStringLiteral("max_output_lines"),
			                          capped ? QStringLiteral("80") : QStringLiteral("5000"));
			processor.setRuntime(&runtime);
			processor.setView(&view);
			runtime.setCommandProcessor(&processor);
			view.setRuntime(&runtime);
			observer.setRuntimeObserver(&runtime);
			const auto detach = qScopeGuard(
			    [&]
			    {
				    observer.setRuntimeObserver(nullptr);
				    view.setRuntime(nullptr);
				    runtime.setCommandProcessor(nullptr);
				    processor.setView(nullptr);
				    processor.setRuntime(nullptr);
			    });
			QObject::connect(&runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			view.resize(640, 320);
			observer.resize(700, 360);
			view.show();
			observer.show();
			runtime.beginOutputViewMutationBatch();
			for (int i = 0; i < 80; ++i)
				runtime.addLine(QStringLiteral("primer %1").arg(i), WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QVERIFY(view.m_nativePrimaryPaintState.valid);
			QVERIFY(observer.m_nativePrimaryPaintState.valid);
			QImage before(view.m_nativeOutputCanvas->size(), QImage::Format_ARGB32_Premultiplied);
			before.fill(Qt::transparent);
			{
				QPainter painter(&before);
				view.paintNativeOutputCanvas(&painter, QRegion(before.rect()));
			}
			const auto    source           = view.m_nativePrimaryPaintState;
			const quint64 observerRevision = observer.m_nativePrimaryPaintState.renderRevision;
			QSignalSpy    readyChunks(&runtime, &WorldRuntime::incomingPresentationReady);
			qsizetype     readyBeforeAdmission = 0;
			int           observedLines        = 0;
			QObject::connect(&runtime, &WorldRuntime::incomingStyledLineReceived, &view,
			                 [&]
			                 {
				                 ++observedLines;
				                 QCOMPARE(readyChunks.count(), readyBeforeAdmission);
				                 QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
				                 if (!pendingCopy || readyBeforeAdmission == 0)
					                 QVERIFY(!view.m_nativeOutputScrollBlitPending);
			                 });
			runtime.receiveRawData(QByteArrayLiteral("incoming one\r\nincoming two\r\n"));
			QCOMPARE(observedLines, 2);
			QCOMPARE(readyChunks.count(), 1);
			QByteArray nop;
			nop.append(static_cast<char>(0xFF));
			nop.append(static_cast<char>(0xF1));
			runtime.receiveRawData(nop);
			QCOMPARE(readyChunks.count(), qsizetype{2});
			QCOMPARE(readyChunks.constLast(), (QList<QVariant>{false, false, false}));
			QVERIFY(view.m_nativeRuntimeOutputPresentationQueued);
			QVERIFY(view.m_nativeRenderModel->m_nativeRenderCacheDelta.fromRevision > source.renderRevision);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QVERIFY(view.m_nativeOutputScrollBlitPending);
			if (pendingCopy)
			{
				const quint64 previousTarget = view.m_nativeOutputScrollBlitTargetState.renderRevision;
				readyBeforeAdmission         = readyChunks.count();
				runtime.receiveRawData(QByteArrayLiteral("incoming three\r\nincoming four\r\n"));
				QCOMPARE(observedLines, 4);
				QCOMPARE(readyChunks.count(), qsizetype{3});
				QVERIFY(view.m_nativeRenderModel->m_nativeRenderCacheDelta.fromRevision > previousTarget);
				QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
				QVERIFY(view.m_nativeOutputScrollBlitPending);
			}
			QCoreApplication::sendPostedEvents(&observer, QEvent::MetaCall);
			QVERIFY(observer.m_nativeOutputScrollBlitPending);
			QCOMPARE(observer.m_nativePrimaryPaintState.renderRevision, observerRevision);
			QCOMPARE(observer.m_nativeOutputScrollBlitTargetState.renderRevision,
			         view.m_nativeOutputScrollBlitTargetState.renderRevision);
			const QRect   pane   = view.nativeOutputPaneRect(view.m_output);
			const QRegion damage = view.m_nativeOutputScrollBlitRepaintRegion;
			QVERIFY(!damage.isEmpty());
			QVERIFY(damage != QRegion(pane));
			const auto &target = view.m_nativeOutputScrollBlitTargetState;
			const auto  common =
			    std::ranges::find(source.visibleLineKeys, target.visibleLineKeys.constFirst());
			QVERIFY(common != source.visibleLineKeys.cend());
			const auto index = std::distance(source.visibleLineKeys.cbegin(), common);
			const int  shift = target.visibleLineTops.constFirst() - source.visibleLineTops.at(index);
			QVERIFY(shift < 0);
			// Emulate the backing-store copy, then paint only the damage requested by the transaction.
			// A QWidget grab would repaint the widget and could conceal missing incremental damage.
			QImage incremental = before;
			{
				QPainter painter(&incremental);
				painter.setClipRect(pane);
				painter.drawImage(QPoint(0, shift), before);
			}
			{
				QPainter painter(&incremental);
				view.paintNativeOutputCanvas(&painter, damage);
			}
			QVERIFY(!view.m_nativeOutputScrollBlitPending);
			QImage full(before.size(), before.format());
			full.fill(Qt::transparent);
			{
				QPainter painter(&full);
				view.paintNativeOutputCanvas(&painter, QRegion(full.rect()));
			}
			QCOMPARE(incremental, full);
		}

		/** @brief Coalesces scroll damage with Qt's own update instead of repainting it in a later event. */
		void nativeOutputScrollBlitSubmitsDamageBeforeWidgetPaint()
		{
			WorldRuntime runtime;
			WorldView    view;
			runtime.setWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("80"));
			view.setRuntime(&runtime);
			view.resize(640, 320);
			view.show();
			runtime.beginOutputViewMutationBatch();
			for (int i = 0; i < 80; ++i)
				runtime.addLine(QStringLiteral("primer %1").arg(i), WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QVERIFY(view.m_nativePrimaryPaintState.valid);
			PaintEventCounter paints;
			view.m_nativeOutputCanvas->installEventFilter(&paints);
			for (int i = 0; i < 2; ++i)
			{
				runtime.beginOutputViewMutationBatch();
				runtime.addLine(QStringLiteral("appended %1").arg(i), WorldRuntime::LineOutput, true);
				runtime.endOutputViewMutationBatch();
			}
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QVERIFY(view.m_nativeOutputScrollBlitPending);
			QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
			QCOMPARE(paints.count(), 1);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCoreApplication::sendPostedEvents(nullptr, QEvent::UpdateRequest);
			QCOMPARE(paints.count(), 1);
			QVERIFY(!view.m_nativeOutputScrollBlitPending);
			view.m_nativeOutputCanvas->removeEventFilter(&paints);
			view.setRuntime(nullptr);
		}

		/** @brief Supplies interruptions that must discard an incomplete scroll-copy baseline. */
		void nativeOutputScrollBlitRejectsInterruptedChanges_data()
		{
			QTest::addColumn<int>("interruption");
			QTest::newRow("tail-delete-between-appends") << 0;
			QTest::newRow("paint-before-next-presentation") << 1;
			QTest::newRow("hidden-view") << 2;
			QTest::newRow("rebound-view") << 3;
		}

		/** @brief Keeps unsupported changes, early paints and binding changes out of scroll reuse. */
		void nativeOutputScrollBlitRejectsInterruptedChanges()
		{
			QFETCH(int, interruption);
			WorldRuntime runtime;
			WorldRuntime other;
			WorldView    view;
			view.setRuntime(&runtime);
			view.resize(640, 320);
			view.show();
			runtime.beginOutputViewMutationBatch();
			for (int i = 0; i < 80; ++i)
				runtime.addLine(QStringLiteral("primer %1").arg(i), WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QVERIFY(view.m_nativePrimaryPaintState.valid);
			const auto append = [&runtime]
			{
				runtime.beginOutputViewMutationBatch();
				runtime.addLine(QStringLiteral("appended"), WorldRuntime::LineOutput, true);
				runtime.endOutputViewMutationBatch();
			};
			append();
			if (interruption == 0)
			{
				runtime.beginOutputViewMutationBatch();
				runtime.deleteLines(2);
				runtime.endOutputViewMutationBatch();
				append();
				QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
				QVERIFY(!view.m_nativeOutputScrollBlitPending);
			}
			else
			{
				QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
				QVERIFY(view.m_nativeOutputScrollBlitPending);
				const QRegion oldDamage = view.m_nativeOutputScrollBlitRepaintRegion;
				append();
				if (interruption == 1)
				{
					QImage image(view.m_nativeOutputCanvas->size(), QImage::Format_ARGB32_Premultiplied);
					image.fill(Qt::transparent);
					QPainter painter(&image);
					view.paintNativeOutputCanvas(&painter, oldDamage);
					QVERIFY(!view.m_nativeOutputScrollBlitPending);
					QVERIFY(view.m_nativeOutputRepaintAll);
					QVERIFY(!view.m_nativePrimaryPaintState.valid);
				}
				else if (interruption == 2)
				{
					view.setOutputPresentationExposed(false);
					append();
					QVERIFY(!view.m_nativeOutputScrollBlitPending);
					QCOMPARE(view.m_nativeOutputScrollChanges.revision, quint64{0});
					view.setOutputPresentationExposed(true);
				}
				else
				{
					other.addLine(QStringLiteral("other world"), WorldRuntime::LineOutput, true);
					view.setRuntime(&other);
					QVERIFY(!view.m_nativeOutputScrollBlitPending);
					QCOMPARE(view.m_nativeOutputScrollChanges.revision, quint64{0});
				}
			}
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QVERIFY(!view.m_nativeOutputScrollBlitPending);
			QVERIFY(view.m_nativePrimaryPaintState.valid);
			QCOMPARE(view.m_nativePrimaryPaintState.renderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			view.setRuntime(nullptr);
		}

		void nativeOutputScrollBlitAccumulatesConsecutiveAppendsBeforePaint()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 320);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			for (int index = 0; index < 80; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("scroll-primer-%1").arg(index),
				                                            true);
			}
			QCoreApplication::processEvents();

			QVERIFY(view.m_nativePrimaryPaintState.valid);
			const quint64 paintedRevision = view.m_nativePrimaryPaintState.renderRevision;
			QCOMPARE(paintedRevision, view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("scroll-pending-one"), true);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QVERIFY(view.m_nativeOutputScrollBlitPending);
			QCOMPARE(view.m_nativePrimaryPaintState.renderRevision, paintedRevision);
			const quint64 firstTargetRevision = view.m_nativeOutputScrollBlitTargetState.renderRevision;
			QVERIFY(firstTargetRevision > paintedRevision);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("scroll-pending-two"), true);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QVERIFY(view.m_nativeOutputScrollBlitPending);
			QCOMPARE(view.m_nativePrimaryPaintState.renderRevision, paintedRevision);
			QVERIFY(view.m_nativeOutputScrollBlitTargetState.renderRevision > firstTargetRevision);
			QCOMPARE(view.m_nativeOutputScrollBlitTargetState.renderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QVERIFY(!view.m_nativeOutputScrollBlitRepaintRegion.isEmpty());
			const QRect paneRect = view.nativeOutputPaneRect(view.m_output);
			QVERIFY2(view.m_nativeOutputScrollBlitRepaintRegion != QRegion(paneRect),
			         qPrintable(QStringLiteral("pane=%1,%2 %3x%4 repaint=%5 underlay=%6")
			                        .arg(paneRect.x())
			                        .arg(paneRect.y())
			                        .arg(paneRect.width())
			                        .arg(paneRect.height())
			                        .arg(view.m_nativeOutputScrollBlitRepaintRegion.rectCount())
			                        .arg(view.m_nativeOutputPaintPlan.underlayOpaque.rectCount())));

			QCoreApplication::processEvents();
			QTRY_VERIFY(!view.m_nativeOutputScrollBlitPending);
			QCOMPARE(view.m_nativePrimaryPaintState.renderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			resetTestState();
		}

		void nativeOutputScrollBlitHandlesCappedHeadTrimWithStableScrollBars()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("80"));

			WorldView view;
			view.resize(640, 320);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			const QString wrappedLine = QStringLiteral("wrapped-output-first\nwrapped-output-second\n"
			                                           "wrapped-output-third");
			const QString shortLine   = QStringLiteral("short-output");
			for (int index = 0; index < 80; ++index)
			{
				const QString &text = index == 0 ? wrappedLine : shortLine;
				runtimeForTest()->addLine(text, WorldRuntime::LineOutput, true);
			}
			QCoreApplication::processEvents();

			auto *const nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);
			nativeCanvas->repaint();
			QCoreApplication::processEvents();
			QVERIFY(view.m_nativePrimaryPaintState.valid);
			QCOMPARE(view.m_nativeLayoutSlots.constFirst().visualRows, 3);
			QTextBrowser *const outputBrowser = findVisibleOutputBrowser(view);
			QVERIFY(outputBrowser);
			QVERIFY(outputBrowser->verticalScrollBar());
			const int originalScrollValue = outputBrowser->verticalScrollBar()->value();
			const int originalScrollMax   = outputBrowser->verticalScrollBar()->maximum();
			QCOMPARE(originalScrollValue, originalScrollMax);

			runtimeForTest()->addLine(wrappedLine, WorldRuntime::LineOutput, true);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.kind,
			         WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend);
			QVERIFY(view.m_nativeRenderModel->m_nativeRenderCacheDelta.headTrimCount > 0);
			QCOMPARE(outputBrowser->verticalScrollBar()->value(), originalScrollValue);
			QCOMPARE(outputBrowser->verticalScrollBar()->maximum(), originalScrollMax);
			QVERIFY(view.m_nativeOutputScrollBlitPending);
			QCOMPARE(view.m_nativeLayoutSlots.constLast().visualRows, 3);
			const quint64 firstTargetRevision = view.m_nativeOutputScrollBlitTargetState.renderRevision;

			runtimeOutputForTest(view).appendOutputText(shortLine, true);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCOMPARE(outputBrowser->verticalScrollBar()->value(), originalScrollValue);
			QCOMPARE(outputBrowser->verticalScrollBar()->maximum(), originalScrollMax);
			QVERIFY(view.m_nativeOutputScrollBlitPending);
			QVERIFY(view.m_nativeOutputScrollBlitTargetState.renderRevision > firstTargetRevision);
			const QRect paneRect = view.nativeOutputPaneRect(view.m_output);
			QVERIFY(!view.m_nativeOutputScrollBlitRepaintRegion.isEmpty());
			QCOMPARE(view.m_nativeOutputScrollBlitRepaintRegion.boundingRect().bottom(), paneRect.bottom());

			QCoreApplication::processEvents();
			QTRY_VERIFY(!view.m_nativeOutputScrollBlitPending);
			const QImage incrementallyPainted = nativeCanvas->grab().toImage();
			view.requestNativeOutputRepaint();
			QCoreApplication::processEvents();
			const QImage fullyPainted = nativeCanvas->grab().toImage();
			QCOMPARE(incrementallyPainted, fullyPainted);

			view.m_fadeEnabled = true;
			runtimeOutputForTest(view).appendOutputText(shortLine, true);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QVERIFY(!view.m_nativeOutputScrollBlitPending);
			view.m_fadeEnabled = false;
			QCoreApplication::processEvents();

			view.setOutputSelection(80, 80, 1, 3);
			QCoreApplication::processEvents();
			runtimeOutputForTest(view).appendOutputText(shortLine, true);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QVERIFY(!view.m_nativeOutputScrollBlitPending);

			resetTestState();
		}

		void hiddenOutputPresentationKeepsLogicalStateCurrentWithoutWidgetWrites()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("80"));

			WorldView view;
			view.resize(640, 320);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			for (int index = 0; index < 80; ++index)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("hidden-primer-%1").arg(index),
				                                            true);
			QCoreApplication::processEvents();

			QTextBrowser *const outputBrowser = findVisibleOutputBrowser(view);
			QVERIFY(outputBrowser);
			QScrollBar *const physicalBar = outputBrowser->verticalScrollBar();
			QVERIFY(physicalBar);
			auto *const nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);
			const int physicalMaximumBefore = physicalBar->maximum();
			const int physicalValueBefore   = physicalBar->value();

			view.setOutputPresentationExposed(false);
			QVERIFY(!view.outputPresentationExposed());
			QVERIFY(!nativeCanvas->updatesEnabled());
			const quint64 renderRevisionBeforeSetting =
			    view.m_nativeRenderModel->m_nativeRenderLineCacheRevision;
			setTestWorldAttribute(QStringLiteral("line_spacing"), QStringLiteral("100"));
			view.applyRuntimeSettingsWithoutOutputRebuild();
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCacheRevision, renderRevisionBeforeSetting);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision, renderRevisionBeforeSetting);
			QCOMPARE(view.m_nativeLayoutCachedLineSpacing, 100);
			for (int index = 0; index < 12; ++index)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("hidden-update-%1").arg(index),
				                                            true);
			QCoreApplication::processEvents();

			QCOMPARE(view.m_nativeConsumedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);
			QCOMPARE(sizeToInt(view.m_nativeLayoutSlots.size()), 80);
			QVERIFY(view.m_nativePrimaryScrollState.valid);
			QVERIFY(view.m_nativePrimaryScrollState.maximum > physicalMaximumBefore);
			QCOMPARE(view.m_nativePrimaryScrollState.value, view.m_nativePrimaryScrollState.maximum);
			QCOMPARE(view.outputScrollPosition(), view.m_nativePrimaryScrollState.value);
			QCOMPARE(physicalBar->maximum(), physicalMaximumBefore);
			QCOMPARE(physicalBar->value(), physicalValueBefore);
			QVERIFY(view.m_outputPresentationRepaintDeferred);
			const int logicalMaximum = view.m_nativePrimaryScrollState.maximum;
			const int logicalValue   = view.m_nativePrimaryScrollState.value;
			physicalBar->setRange(0, 3);
			physicalBar->setValue(1);
			QCOMPARE(view.m_nativePrimaryScrollState.maximum, logicalMaximum);
			QCOMPARE(view.m_nativePrimaryScrollState.value, logicalValue);

			QVERIFY(view.m_outputScrollBar);
			QVERIFY(!view.m_outputScrollBar->isHidden());
			QCOMPARE(view.setOutputScroll(-1, false), eOK);
			QVERIFY(!view.outputScrollBarVisible());
			QVERIFY(!view.m_outputScrollBar->isHidden());
			const int measurementsBeforeExposure = view.m_nativeLayoutRowMeasurements;
			const int resetsBeforeExposure       = view.m_nativeLayoutCacheResets;

			view.setOutputPresentationExposed(true);
			QVERIFY(view.outputPresentationExposed());
			QVERIFY(nativeCanvas->updatesEnabled());
			QCOMPARE(physicalBar->maximum(), view.m_nativePrimaryScrollState.maximum);
			QCOMPARE(physicalBar->value(), view.m_nativePrimaryScrollState.value);
			QVERIFY(view.m_outputScrollBar->isHidden());
			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBeforeExposure);
			QCOMPARE(view.m_nativeLayoutRowMeasurements, measurementsBeforeExposure);

			QCoreApplication::processEvents();
			QTRY_VERIFY(!view.m_nativeOutputRepaintQueued);
			QCOMPARE(view.outputLines().constLast(), QStringLiteral("hidden-update-11"));
			resetTestState();
		}

		void textRectangleExtremeGeometryRemainsBounded()
		{
			resetTestState();

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QVERIFY(outputStack->width() > 400);
			QVERIFY(outputStack->height() > 300);

			g_textRectangle.left             = 70;
			g_textRectangle.top              = 60;
			g_textRectangle.right            = 480;
			g_textRectangle.bottom           = 340;
			g_textRectangle.borderOffset     = std::numeric_limits<int>::max();
			g_textRectangle.borderWidth      = std::numeric_limits<int>::max();
			g_textRectangle.borderColour     = 0x000000FF;
			g_textRectangle.outsideFillStyle = 1;
			setTestTextRectangle(g_textRectangle);
			view.updateWrapMargin();
			QCoreApplication::processEvents();

			const QRect outputRect = outputStack->rect();
			QVERIFY(view.textRectangleCompatibilityRegionWithin(outputRect) == QRegion(outputRect));
			constexpr QColor sentinel(255, 0, 255);
			QImage           frameImage(outputStack->size(), QImage::Format_ARGB32);
			frameImage.fill(sentinel);
			{
				QPainter painter(&frameImage);
				view.paintTextRectangleCompatibilityFrame(&painter, QRegion(outputRect));
			}
			QCOMPARE(frameImage.pixelColor(outputRect.topLeft()),
			         MiniWindowUtils::colorFromRef(g_textRectangle.borderColour));

			WorldRuntime::TextRectangleSettings extremeSettings;
			extremeSettings.left   = std::numeric_limits<int>::max();
			extremeSettings.top    = std::numeric_limits<int>::max();
			extremeSettings.right  = -1;
			extremeSettings.bottom = -1;
			QVERIFY(view.textRectangleChangeDirtyRegion(extremeSettings, extremeSettings).isEmpty());

			extremeSettings.left   = std::numeric_limits<int>::min();
			extremeSettings.top    = std::numeric_limits<int>::min();
			extremeSettings.right  = 0;
			extremeSettings.bottom = 0;
			QVERIFY(view.textRectangleChangeDirtyRegion(extremeSettings, extremeSettings) ==
			        QRegion(outputRect));

			resetTestState();
		}

		void overlayMiniWindowsRemainAboveNoWrapText()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("0"));

			WorldView view;
			view.resize(900, 640);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			// Force long unwrapped output that crosses the overlay miniwindow bounds.
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("W").repeated(1200), true);
			QCoreApplication::processEvents();

			constexpr QColor overlayColour(255, 0, 255, 255);
			const QRect      overlayRect(120, 0, 220, 30);
			appendTestMiniWindow(QStringLiteral("overlay-nowrap"), overlayRect, 0, overlayColour);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			outputStack->update();
			QCoreApplication::processEvents();

			const QImage image = outputStack->grab().toImage();
			QVERIFY(!image.isNull());
			const QRect sampleRect = overlayRect.intersected(image.rect());
			QVERIFY(!sampleRect.isEmpty());
			for (int y = sampleRect.top(); y <= sampleRect.bottom(); ++y)
			{
				for (int x = sampleRect.left(); x <= sampleRect.right(); ++x)
				{
					const QColor sample = image.pixelColor(x, y);
					QVERIFY2(colorsMatchExactly(sample, overlayColour),
					         "No-wrap output painted above overlay miniwindow.");
				}
			}

			resetTestState();
		}

		void nativeOutputRendererUsesIncrementalCacheForAppends()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("inc-one"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const int rebuildsBefore = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			const int updatesBefore = nativeCanvas->property("qmud_native_cache_incremental_updates").toInt();
			QVERIFY(rebuildsBefore > 0 || updatesBefore > 0);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("inc-two"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 2);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("inc-two"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(), rebuildsBefore);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_cache_incremental_updates").toInt() >
			            updatesBefore);
			resetTestState();
		}

		void nativeOutputRendererCommitsIncomingPartialLineIncrementally()
		{
			resetTestState();

			{
				WorldRuntime *const runtime = runtimeForTest();
				WorldChildWindow    window(QStringLiteral("Incoming partial output"));
				window.setRuntime(runtime);
				WorldView &view = *window.view();
				view.resize(640, 420);
				view.show();
				QCoreApplication::processEvents();

				auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
				QVERIFY(nativeCanvas);

				runtime->receiveRawData(QByteArrayLiteral("tail-open"));
				QCoreApplication::processEvents();
				nativeCanvas->update();
				QCoreApplication::processEvents();

				QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 1);
				QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
				             QStringLiteral("tail-open"));

				const int rebuildsBefore = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();

				QVERIFY(view.commitPendingIncomingPartialOutput());

				nativeCanvas->update();
				QCoreApplication::processEvents();

				QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 1);
				QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
				             QStringLiteral("tail-open"));
				QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(),
				             rebuildsBefore);
			}
			resetTestState();
		}

		void nativeOutputRendererKeepsIncrementalAppendAfterRuntimeSettingsPin()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("settings-one"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 1);
			const int rebuildsBeforeSettings =
			    nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();

			view.applyRuntimeSettings();
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const int rebuildsAfterSettings =
			    nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			const int updatesBeforeAppend =
			    nativeCanvas->property("qmud_native_cache_incremental_updates").toInt();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("settings-two"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 2);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("settings-two"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(),
			             rebuildsAfterSettings);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_cache_incremental_updates").toInt() >
			            updatesBeforeAppend);
			QVERIFY(rebuildsAfterSettings >= rebuildsBeforeSettings);
			resetTestState();
		}

		void nativeOutputRendererNonContiguousLineNumbersReuseCacheOnStablePaints()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(3);
			for (int i = 0; i < 3; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("noncontig-%1").arg(i);
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				entry.lineNumber = (i + 1) * 10;
				restoredLines.push_back(entry);
			}
			runtimeForTest()->replaceOutputLines(restoredLines);
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 3);
			const int rebuildsBeforeStablePaint =
			    nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();

			nativeCanvas->repaint();
			QCoreApplication::processEvents();
			const int rebuildsAfterFirstStablePaint =
			    nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			QVERIFY(rebuildsAfterFirstStablePaint >= rebuildsBeforeStablePaint);

			nativeCanvas->update();
			QCoreApplication::processEvents();
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(),
			             rebuildsAfterFirstStablePaint);
			resetTestState();
		}

		void nativeOutputRendererNonContiguousRollingWindowStaysIncremental()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("4"));

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(4);
			for (int i = 0; i < 4; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("noncontig-roll-%1").arg(i);
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				entry.lineNumber = (i + 1) * 10;
				restoredLines.push_back(entry);
			}
			runtimeForTest()->replaceOutputLines(restoredLines);
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 4);
			const int rebuildsBefore = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			const int updatesBefore = nativeCanvas->property("qmud_native_cache_incremental_updates").toInt();
			const int trimDropsBefore = nativeCanvas->property("qmud_native_cache_trim_drops").toInt();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("noncontig-roll-4"), true);

			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 4);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("noncontig-roll-4"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(), rebuildsBefore);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_cache_incremental_updates").toInt() >
			            updatesBefore);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_cache_trim_drops").toInt() > trimDropsBefore);
			resetTestState();
		}

		void nativeOutputRendererCappedAnchoredInsertionAndOutOfOrderHeadEvictionStayIncremental()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("4"));

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);
			for (int index = 0; index < 4; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("anchored-cap-%1").arg(index),
				                                            true);
			}
			QCoreApplication::processEvents();
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			WorldRuntime *const runtime         = runtimeForTest();
			const qint64        firstLineNumber = runtime->lines().constFirst().lineNumber;
			const int softRebuildsBefore = nativeCanvas->property("qmud_native_cache_soft_rebuilds").toInt();
			const int disjointBefore =
			    nativeCanvas->property("qmud_native_cache_rebuild_reason_runtime_disjoint").toInt();
			const int restitchFailuresBefore =
			    nativeCanvas->property("qmud_native_cache_rebuild_reason_restitch_failure").toInt();

			runtime->beginOutputViewMutationBatch();
			const bool insertionApplied = runtime->writeLuaCallbackOutputAtLineAnchor(
			    firstLineNumber, 1, 1, false, QStringLiteral("anchored-inserted"), WorldRuntime::LineNote, {},
			    true);
			runtime->endOutputViewMutationBatch();
			QVERIFY(insertionApplied);
			QCoreApplication::processEvents();
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QCOMPARE(runtime->lines().size(), 4);
			QCOMPARE(view.outputLines(),
			         QStringList({QStringLiteral("anchored-inserted"), QStringLiteral("anchored-cap-1"),
			                      QStringLiteral("anchored-cap-2"), QStringLiteral("anchored-cap-3")}));
			QCOMPARE(nativeCanvas->property("qmud_native_cache_soft_rebuilds").toInt(), softRebuildsBefore);
			QCOMPARE(nativeCanvas->property("qmud_native_cache_rebuild_reason_restitch_failure").toInt(),
			         restitchFailuresBefore);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("anchored-tail"), true);
			QCoreApplication::processEvents();
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QCOMPARE(runtime->lines().size(), 4);
			QCOMPARE(view.outputLines(),
			         QStringList({QStringLiteral("anchored-cap-1"), QStringLiteral("anchored-cap-2"),
			                      QStringLiteral("anchored-cap-3"), QStringLiteral("anchored-tail")}));
			QCOMPARE(nativeCanvas->property("qmud_native_cache_soft_rebuilds").toInt(), softRebuildsBefore);
			QCOMPARE(nativeCanvas->property("qmud_native_cache_rebuild_reason_runtime_disjoint").toInt(),
			         disjointBefore);
			QCOMPARE(nativeCanvas->property("qmud_native_cache_rebuild_reason_restitch_failure").toInt(),
			         restitchFailuresBefore);
			resetTestState();
		}

		void nativeOutputRendererCappedMultiSegmentInsertionTracksPresentedHeadExactly()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("4"));

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();
			for (int index = 0; index < 4; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("multi-segment-cap-%1").arg(index),
				                                            true);
			}

			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(initialLines.size()), 4);
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(initialLines, 400, 400, 0, layoutFont);
			makeNativeLayoutCacheExact(view, initialLines, 400, 400, 0, layoutFont);
			const QTextLayout *const retainedSuffixLayout = view.nativeLayoutForLine(2);
			QVERIFY(retainedSuffixLayout);

			const qint64 firstLineNumber = runtime->lines().constFirst().lineNumber;
			runtime->beginOutputViewMutationBatch();
			const bool inserted = runtime->writeLuaCallbackOutputAtLineAnchor(
			    firstLineNumber, 1, 1, false,
			    QStringLiteral("multi-segment-insert-1\nmulti-segment-insert-2\nmulti-segment-insert-3"),
			    WorldRuntime::LineNote, {}, true);
			runtime->endOutputViewMutationBatch();
			QVERIFY(inserted);

			const WorldView::NativeOutputRenderLines &finalLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(finalLines.size()), 4);
			QCOMPARE(finalLines.at(0).text, QStringLiteral("multi-segment-insert-3"));
			QCOMPARE(finalLines.at(1).text, QStringLiteral("multi-segment-cap-1"));
			QCOMPARE(finalLines.at(2).text, QStringLiteral("multi-segment-cap-2"));
			QCOMPARE(finalLines.at(3).text, QStringLiteral("multi-segment-cap-3"));
			const WorldView::NativeRenderCacheDelta &delta =
			    view.m_nativeRenderModel->m_nativeRenderCacheDelta;
			QCOMPARE(delta.kind, WorldView::NativeRenderCacheDeltaKind::RuntimeRangeRestitch);
			QCOMPARE(delta.headTrimCount, 1);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			view.ensureNativeLayoutCaches(finalLines, 400, 400, 0, layoutFont);
			QCOMPARE(view.nativeLayoutForLine(2), retainedSuffixLayout);
			resetTestState();
		}

		void nativeOutputRendererCappedCallbackTailInsertionUsesExactAppendRange()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("4"));

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();
			for (int index = 0; index < 4; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("callback-tail-%1").arg(index),
				                                            true);
			}

			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(initialLines.size()), 4);
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(initialLines, 400, 400, 0, layoutFont);
			makeNativeLayoutCacheExact(view, initialLines, 400, 400, 0, layoutFont);
			const QTextLayout *const retainedAnchorLayout = view.nativeLayoutForLine(3);
			QVERIFY(retainedAnchorLayout);

			const qint64 anchorLineNumber = runtime->lines().constLast().lineNumber;
			const bool   inserted         = runtime->writeLuaCallbackOutputAtLineAnchor(
			    anchorLineNumber, 4, 1, false,
			    QStringLiteral("callback-tail-insert-1\ncallback-tail-insert-2\ncallback-tail-insert-3"),
			    WorldRuntime::LineNote, {}, true);
			QVERIFY(inserted);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex, -1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive, -1);
			QVERIFY(view.m_nativeRenderModel->m_nativeRuntimeAppendPending);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex, 1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive, 4);

			const WorldView::NativeOutputRenderLines &finalLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(finalLines.size()), 4);
			QCOMPARE(finalLines.at(0).text, QStringLiteral("callback-tail-3"));
			QCOMPARE(finalLines.at(1).text, QStringLiteral("callback-tail-insert-1"));
			QCOMPARE(finalLines.at(2).text, QStringLiteral("callback-tail-insert-2"));
			QCOMPARE(finalLines.at(3).text, QStringLiteral("callback-tail-insert-3"));
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.kind,
			         WorldView::NativeRenderCacheDeltaKind::HeadTrimTailAppend);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.headTrimCount, 3);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			view.ensureNativeLayoutCaches(finalLines, 400, 400, 0, layoutFont);
			QCOMPARE(view.nativeLayoutForLine(0), retainedAnchorLayout);
			resetTestState();
		}

		void nativeOutputRendererCallbackHorizontalRuleTracksChangedAndAppendedTailRanges()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();
			for (int index = 0; index < 4; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("callback-rule-primer-%1").arg(index), true);
			}
			runtime->addLine(QStringLiteral("callback-rule-open-line"), WorldRuntime::LineOutput, false);

			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(initialLines.size()), 5);
			QVERIFY(!runtime->lines().constLast().hardReturn);
			const QFont layoutFont;
			view.ensureNativeLayoutCaches(initialLines, 400, 400, 0, layoutFont);
			makeNativeLayoutCacheExact(view, initialLines, 400, 400, 0, layoutFont);
			const QTextLayout *const retainedPrefixLayout = view.nativeLayoutForLine(2);
			QVERIFY(retainedPrefixLayout);

			const qint64 anchorLineNumber = runtime->lines().constLast().lineNumber;
			runtime->beginOutputViewMutationBatch();
			auto       finish   = qScopeGuard([runtime] { runtime->endOutputViewMutationBatch(); });
			const bool inserted = runtime->writeLuaCallbackOutputAtLineAnchor(
			    anchorLineNumber, 5, 1, false, QString(), WorldRuntime::LineHorizontalRule, {}, true);
			WorldRuntimeTestAccess::flushOutputViewMutationBatch(*runtime);
			QVERIFY(inserted);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex, 4);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive, 5);
			QVERIFY(view.m_nativeRenderModel->m_nativeRuntimeAppendPending);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex, 5);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive, 6);

			runtime->endOutputViewMutationBatch();
			finish.dismiss();

			const WorldView::NativeOutputRenderLines &finalLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(finalLines.size()), 6);
			QVERIFY(runtime->lines().at(4).hardReturn);
			QVERIFY((finalLines.at(5).flags & WorldRuntime::LineHorizontalRule) != 0);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.kind,
			         WorldView::NativeRenderCacheDeltaKind::RuntimeRangeRestitch);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.replaceFirstLine, 4);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.removedLineCount, 1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.insertedLineCount, 2);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			view.ensureNativeLayoutCaches(finalLines, 400, 400, 0, layoutFont);
			QCOMPARE(view.nativeLayoutForLine(2), retainedPrefixLayout);
			resetTestState();
		}

		void nativeOutputRendererTriggerReplacementKeepsExactTailRange()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();

			constexpr int kPrimerLineCount = 128;
			for (int index = 0; index < kPrimerLineCount; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("trigger-range-primer-%1").arg(index), true);
			}
			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(initialLines.size()), kPrimerLineCount);

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(initialLines, 400, 400, 0, layoutFont);
			makeNativeLayoutCacheExact(view, initialLines, 400, 400, 0, layoutFont);
			const QTextLayout *const retainedLayout = view.nativeLayoutForLine(80);
			QVERIFY(retainedLayout);
			const int resetsBefore       = view.m_nativeLayoutCacheResets;
			const int softRebuildsBefore = view.m_nativeRenderCacheSoftRebuilds;

			runtime->beginOutputViewMutationBatch();
			auto finish = qScopeGuard([runtime] { runtime->endOutputViewMutationBatch(); });
			runtime->beginIncomingLineLuaContext(QStringLiteral("matched incoming line"),
			                                     WorldRuntime::LineOutput, {});
			const bool   reserved         = runtime->reserveIncomingLineLuaContextInBuffer();
			const qint64 anchorLineNumber = runtime->incomingLineLuaContextAbsoluteNumber();
			const bool   hidden           = runtime->hideBufferedIncomingLineLuaContextForReplacement();
			const bool   replaced         = runtime->writeLuaCallbackOutputAtLineAnchor(
			    anchorLineNumber, runtime->incomingLineLuaContextBufferIndex(), 0, true,
			    QStringLiteral("trigger replacement"), WorldRuntime::LineNote, {}, true);
			runtime->endIncomingLineLuaContext();
			WorldRuntimeTestAccess::flushOutputViewMutationBatch(*runtime);

			QVERIFY(reserved);
			QVERIFY(anchorLineNumber > 0);
			QVERIFY(hidden);
			QVERIFY(replaced);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex, -1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive, -1);
			QVERIFY(view.m_nativeRenderModel->m_nativeRuntimeAppendPending);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex, kPrimerLineCount);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive,
			         kPrimerLineCount + 1);

			runtime->endOutputViewMutationBatch();
			finish.dismiss();

			const WorldView::NativeOutputRenderLines &finalLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(finalLines.size()), kPrimerLineCount + 1);
			QCOMPARE(finalLines.constLast().text, QStringLiteral("trigger replacement"));
			QCOMPARE(view.m_nativeRenderCacheSoftRebuilds, softRebuildsBefore);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.kind,
			         WorldView::NativeRenderCacheDeltaKind::TailAppend);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			view.ensureNativeLayoutCaches(finalLines, 400, 400, 0, layoutFont);
			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
			QCOMPARE(view.nativeLayoutForLine(80), retainedLayout);
			resetTestState();
		}

		void outputBufferRangeTransformationComposesStructuralEditsExactly()
		{
			int                  firstIndex         = 40;
			int                  lastIndexExclusive = 43;
			constexpr std::array edits{
			    WorldRuntime::OutputBufferEdit{10, 0, 2},
			    WorldRuntime::OutputBufferEdit{0,  1, 0},
			    WorldRuntime::OutputBufferEdit{42, 2, 1},
			};
			QVERIFY(WorldRuntime::transformOutputBufferRange(firstIndex, lastIndexExclusive, edits));
			QCOMPARE(firstIndex, 41);
			QCOMPARE(lastIndexExclusive, 43);

			firstIndex         = 5;
			lastIndexExclusive = 6;
			constexpr std::array removedRange{
			    WorldRuntime::OutputBufferEdit{5, 1, 0}
            };
			QVERIFY(WorldRuntime::transformOutputBufferRange(firstIndex, lastIndexExclusive, removedRange));
			QCOMPARE(firstIndex, 5);
			QCOMPARE(lastIndexExclusive, 5);

			constexpr std::array insertedAtCollapsedBoundary{
			    WorldRuntime::OutputBufferEdit{5, 0, 2}
            };
			QVERIFY(WorldRuntime::transformOutputBufferRange(firstIndex, lastIndexExclusive,
			                                                 insertedAtCollapsedBoundary));
			QCOMPARE(firstIndex, 5);
			QCOMPARE(lastIndexExclusive, 5);
		}

		void nativeOutputRendererDeleteThenInsertSameBoundaryKeepsExactRange()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();

			constexpr int kPrimerLineCount  = 128;
			constexpr int kReplacementIndex = kPrimerLineCount;
			for (int index = 0; index < kPrimerLineCount; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("same-boundary-primer-%1").arg(index), true);
			}
			runtime->beginIncomingLineLuaContext(QStringLiteral("hidden replacement anchor"),
			                                     WorldRuntime::LineOutput, {});
			QVERIFY(runtime->reserveIncomingLineLuaContextInBuffer());
			const qint64 hiddenLineNumber = runtime->incomingLineLuaContextAbsoluteNumber();
			QVERIFY(runtime->hideBufferedIncomingLineLuaContextForReplacement());
			QVERIFY(runtime->writeLuaCallbackOutputAtLineAnchor(
			    hiddenLineNumber, runtime->incomingLineLuaContextBufferIndex(), 1, false,
			    QStringLiteral("tail after hidden anchor"), WorldRuntime::LineNote, {}, true, 1));
			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(initialLines.size()), kPrimerLineCount + 1);

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(initialLines, 400, 400, 0, layoutFont);
			makeNativeLayoutCacheExact(view, initialLines, 400, 400, 0, layoutFont);
			const QTextLayout *const retainedLayout = view.nativeLayoutForLine(80);
			QVERIFY(retainedLayout);
			const int    softRebuildsBefore  = view.m_nativeRenderCacheSoftRebuilds;
			const qint64 precedingLineNumber = runtime->lines().at(kReplacementIndex - 1).lineNumber;

			runtime->beginOutputViewMutationBatch();
			auto       finish   = qScopeGuard([runtime] { runtime->endOutputViewMutationBatch(); });
			const bool removed  = runtime->removeHiddenLuaContextLineByAbsoluteNumber(hiddenLineNumber);
			const bool inserted = runtime->writeLuaCallbackOutputAtLineAnchor(
			    precedingLineNumber, kReplacementIndex, 1, false, QStringLiteral("same-boundary replacement"),
			    WorldRuntime::LineNote, {}, true, 2);
			WorldRuntimeTestAccess::flushOutputViewMutationBatch(*runtime);

			QVERIFY(removed);
			QVERIFY(inserted);
			QVERIFY(!runtime->outputLineNumbersContiguous());
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex, kReplacementIndex);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive,
			         kReplacementIndex + 1);

			runtime->endOutputViewMutationBatch();
			finish.dismiss();

			const WorldView::NativeOutputRenderLines &finalLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(finalLines.size()), kPrimerLineCount + 2);
			QCOMPARE(finalLines.at(kReplacementIndex).text, QStringLiteral("same-boundary replacement"));
			QCOMPARE(finalLines.at(kReplacementIndex + 1).text, QStringLiteral("tail after hidden anchor"));
			QCOMPARE(view.m_nativeRenderCacheSoftRebuilds, softRebuildsBefore);
			view.ensureNativeLayoutCaches(finalLines, 400, 400, 0, layoutFont);
			QCOMPARE(view.nativeLayoutForLine(80), retainedLayout);
			runtime->endIncomingLineLuaContext();
			runtime->deleteLines(2);
			QVERIFY(runtime->outputLineNumbersContiguous());
			resetTestState();
		}

		void nativeOutputRendererDisjointRangeAndTailAppendPreserveSuffixLayouts()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();

			constexpr int kPrimerLineCount = 128;
			for (int index = 0; index < kPrimerLineCount; ++index)
			{
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("disjoint-range-primer-%1").arg(index), true);
			}
			const WorldView::NativeOutputRenderLines &initialLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(initialLines.size()), kPrimerLineCount);

			const QFont layoutFont;
			view.ensureNativeLayoutCaches(initialLines, 400, 400, 0, layoutFont);
			makeNativeLayoutCacheExact(view, initialLines, 400, 400, 0, layoutFont);
			constexpr int            kOldSuffixIndex = 80;
			const QTextLayout *const suffixLayout    = view.nativeLayoutForLine(kOldSuffixIndex);
			QVERIFY(suffixLayout);
			const int    resetsBefore       = view.m_nativeLayoutCacheResets;
			const int    softRebuildsBefore = view.m_nativeRenderCacheSoftRebuilds;
			const qint64 insertionAnchor    = runtime->lines().at(20).lineNumber;

			runtime->beginOutputViewMutationBatch();
			auto       finish   = qScopeGuard([runtime] { runtime->endOutputViewMutationBatch(); });
			const bool inserted = runtime->writeLuaCallbackOutputAtLineAnchor(
			    insertionAnchor, 21, 1, false, QStringLiteral("middle callback output"),
			    WorldRuntime::LineNote, {}, true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("independent tail output"), true);
			WorldRuntimeTestAccess::flushOutputViewMutationBatch(*runtime);

			QVERIFY(inserted);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchStartIndex, 21);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeRangeRestitchEndIndexExclusive, 22);
			QVERIFY(view.m_nativeRenderModel->m_nativeRuntimeAppendPending);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeFirstAppendedIndex, kPrimerLineCount + 1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRuntimeLastAppendedIndexExclusive,
			         kPrimerLineCount + 2);

			runtime->endOutputViewMutationBatch();
			finish.dismiss();

			const WorldView::NativeOutputRenderLines &finalLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(finalLines.size()), kPrimerLineCount + 2);
			QCOMPARE(finalLines.at(21).text, QStringLiteral("middle callback output"));
			QCOMPARE(finalLines.constLast().text, QStringLiteral("independent tail output"));
			QCOMPARE(view.m_nativeRenderCacheSoftRebuilds, softRebuildsBefore);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderCacheDelta.kind,
			         WorldView::NativeRenderCacheDeltaKind::TailAppend);
			QCOMPARE(view.m_nativeLayoutCachedRenderRevision,
			         view.m_nativeRenderModel->m_nativeRenderLineCacheRevision);

			view.ensureNativeLayoutCaches(finalLines, 400, 400, 0, layoutFont);
			QCOMPARE(view.m_nativeLayoutCacheResets, resetsBefore);
			QCOMPARE(view.nativeLayoutForLine(kOldSuffixIndex + 1), suffixLayout);
			resetTestState();
		}

		void nativeOutputRendererRestitchesEveryChangedMxpActionLine()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("use_mxp"), QStringLiteral("2"));

			WorldRuntime *const   runtime = runtimeForTest();
			WorldView             view;
			WorldCommandProcessor processor;
			view.resize(640, 420);
			view.show();
			setTestRuntime(view, runtime);
			processor.setView(&view);
			processor.setRuntime(runtime);
			runtime->setCommandProcessor(&processor);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLinePartialReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLinePartialReceived);
			view.applyRuntimeSettings();

			runtime->receiveRawData(QByteArrayLiteral("\x1B[6z<send href=\"help &text;\">start-\n"));
			runtime->receiveRawData(QByteArrayLiteral("middle-\n"));
			QTRY_COMPARE(runtime->lines().size(), qsizetype{2});
			QCOMPARE(view.outputLines(), QStringList({QStringLiteral("start-"), QStringLiteral("middle-")}));

			runtime->receiveRawData(QByteArrayLiteral("sample</send>\n"));
			QTRY_COMPARE(runtime->lines().size(), qsizetype{3});
			QCOMPARE(view.outputLines(), QStringList({QStringLiteral("start-"), QStringLiteral("middle-"),
			                                          QStringLiteral("sample")}));

			const QString expectedAction = QStringLiteral("help start-\nmiddle-\nsample");
			for (int renderIndex = 0; renderIndex < 2; ++renderIndex)
			{
				const auto &spans = view.m_nativeRenderModel->m_nativeRenderLineCache.at(renderIndex).spans;
				const auto  actionSpan =
				    std::ranges::find_if(spans, [](const WorldRuntime::StyleSpan &span)
					                     { return span.actionType == WorldRuntime::ActionSend; });
				QVERIFY(actionSpan != spans.cend());
				QCOMPARE(actionSpan->action, expectedAction);
			}
			runtime->setCommandProcessor(nullptr);
			processor.setRuntime(nullptr);
			resetTestState();
		}

		void nativeOutputRendererRestitchesHiddenVisibleTailTransitions()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			view.resize(640, 420);
			view.show();
			setTestRuntimeObserver(view, runtime);
			view.applyRuntimeSettings();

			runtime->beginIncomingLineLuaContext(QStringLiteral("initially-hidden"),
			                                     WorldRuntime::LineOutput | WorldRuntime::LineHidden, {});
			QVERIFY(runtime->reserveIncomingLineLuaContextInBuffer());
			QVERIFY(view.outputLines().isEmpty());
			QVERIFY(runtime->updateBufferedIncomingLineLuaContext(QStringLiteral("now-visible"),
			                                                      WorldRuntime::LineOutput, {}, true));
			QCOMPARE(view.outputLines(), QStringList({QStringLiteral("now-visible")}));
			runtime->endIncomingLineLuaContext();

			runtime->beginIncomingLineLuaContext(QStringLiteral("visible-tail"), WorldRuntime::LineOutput,
			                                     {});
			QVERIFY(runtime->reserveIncomingLineLuaContextInBuffer());
			QCOMPARE(view.outputLines(),
			         QStringList({QStringLiteral("now-visible"), QStringLiteral("visible-tail")}));
			QVERIFY(runtime->hideBufferedIncomingLineLuaContextForReplacement());
			QCOMPARE(view.outputLines(), QStringList({QStringLiteral("now-visible")}));
			runtime->endIncomingLineLuaContext();

			resetTestState();
		}

		void nativeOutputRendererCappedBufferKeepsPluginPromptTailIncremental()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("10"));

			WorldView view;
			view.resize(700, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 10; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("cap-primer-%1").arg(i), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(runtimeForTest()->lines().size(), 10);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 10);
			const int rebuildsBefore = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("cap-room"), true);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("A"), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral(" <---("), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("B"), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral(")---> "), false);
			runtimeOutputForTest(view).appendNoteText(QStringLiteral("C"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("<cap-prompt>"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QCOMPARE(runtimeForTest()->lines().size(), 10);
			QVERIFY(!lines.contains(QStringLiteral("cap-primer-0")));
			QVERIFY(lines.contains(QStringLiteral("cap-room")));
			QVERIFY(lines.contains(QStringLiteral("A <---(B)---> C")));
			QCOMPARE(lines.constLast(), QStringLiteral("<cap-prompt>"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("<cap-prompt>"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(), rebuildsBefore);
			resetTestState();
		}

		void nativeOutputRendererRepeatedCappedPluginPromptCyclesStayIncremental()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("24"));

			WorldView view;
			view.resize(700, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 24; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("cycle-primer-%1").arg(i), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(runtimeForTest()->lines().size(), 24);
			const int rebuildsBefore = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();

			for (int cycle = 0; cycle < 5; ++cycle)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("cycle-room-%1").arg(cycle), true);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("A"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(" <---("), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("B"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(")---> "), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("C"), true);
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("<cycle-prompt-%1>").arg(cycle),
				                                            true);
				QCoreApplication::processEvents();
				nativeCanvas->update();
				QCoreApplication::processEvents();

				const QStringList lines = view.outputLines();
				QCOMPARE(runtimeForTest()->lines().size(), 24);
				QVERIFY(lines.contains(QStringLiteral("A <---(B)---> C")));
				QCOMPARE(lines.constLast(), QStringLiteral("<cycle-prompt-%1>").arg(cycle));
				QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(),
				             rebuildsBefore);
			}
			resetTestState();
		}

		void nativeOutputRendererCappedLuaPluginWorkloadAvoidsFullRebuilds()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("80"));

			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 80; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("guard-primer-%1").arg(i), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const int rebuildsBefore = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			const int restitchFailuresBefore =
			    nativeCanvas->property("qmud_native_cache_rebuild_reason_restitch_failure").toInt();
			const int layoutRowsBefore =
			    nativeCanvas->property("qmud_native_layout_row_measurements").toInt();

			constexpr int kWorkloadCycles = 12;
			for (int cycle = 0; cycle < kWorkloadCycles; ++cycle)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("guard-room-%1").arg(cycle), true);
				view.updatePartialOutputText(QStringLiteral("<guard-prompt-%1> ").arg(cycle));
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("[fixture: alpha / beta text]"),
				                                          true);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("A"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(" <---("), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("B"), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral(")---> "), false);
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("C"), true);
				view.updatePartialOutputText(QStringLiteral("<guard-prompt-%1> ").arg(cycle));
				view.clearPartialOutput();
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("<guard-prompt-%1> look").arg(cycle), true);
				QCoreApplication::processEvents();
				nativeCanvas->update();
				QCoreApplication::processEvents();

				const QStringList lines = view.outputLines();
				QCOMPARE(runtimeForTest()->lines().size(), 80);
				QVERIFY(lines.contains(QStringLiteral("[fixture: alpha / beta text]")));
				QVERIFY(lines.contains(QStringLiteral("A <---(B)---> C")));
				QCOMPARE(lines.constLast(), QStringLiteral("<guard-prompt-%1> look").arg(cycle));
				QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(),
				             rebuildsBefore);
			}

			QCOMPARE(nativeCanvas->property("qmud_native_cache_rebuild_reason_restitch_failure").toInt(),
			         restitchFailuresBefore);
			const int measuredDelta =
			    nativeCanvas->property("qmud_native_layout_row_measurements").toInt() - layoutRowsBefore;
			constexpr int kMaximumLayoutMeasurementsPerCycle = 24;
			QVERIFY2(
			    measuredDelta <= kWorkloadCycles * kMaximumLayoutMeasurementsPerCycle,
			    qPrintable(
			        QStringLiteral("Expected bounded per-cycle layout work, delta=%1").arg(measuredDelta)));
			resetTestState();
		}

		void nativeOutputRendererCappedPartialPromptPluginCycleKeepsPromptTail()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("14"));

			WorldView view;
			view.resize(700, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 14; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("partial-primer-%1").arg(i), true);
			QCoreApplication::processEvents();

			for (int cycle = 0; cycle < 4; ++cycle)
			{
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("partial-room-%1").arg(cycle),
				                                            true);
				view.updatePartialOutputText(QStringLiteral("<partial-prompt-%1> ").arg(cycle));
				runtimeOutputForTest(view).appendNoteText(QStringLiteral("[fixture: alpha / beta text]"),
				                                          true);
				view.updatePartialOutputText(QStringLiteral("<partial-prompt-%1> ").arg(cycle));
				QCoreApplication::processEvents();
				QCOMPARE(view.outputLines().constLast(), QStringLiteral("<partial-prompt-%1> ").arg(cycle));

				view.clearPartialOutput();
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("<partial-prompt-%1> look").arg(cycle), true);
				QCoreApplication::processEvents();
				nativeCanvas->update();
				QCoreApplication::processEvents();

				const QStringList lines = view.outputLines();
				QCOMPARE(runtimeForTest()->lines().size(), 14);
				QVERIFY(lines.contains(QStringLiteral("[fixture: alpha / beta text]")));
				QCOMPARE(lines.constLast(), QStringLiteral("<partial-prompt-%1> look").arg(cycle));
				QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
				             QStringLiteral("<partial-prompt-%1> look").arg(cycle));
			}
			resetTestState();
		}

		void nativeOutputForcedPaintUsesPromptPluginRestitchPresentation()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("14"));

			WorldView view;
			view.resize(700, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 14; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("paint-sync-primer-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();
			QVERIFY(!nativeCanvas->grab().isNull());
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("paint-sync-primer-13"));

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("paint-sync-room"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("<paint-sync-prompt> look"), true);
			QCoreApplication::processEvents();
			QVERIFY(!nativeCanvas->grab().isNull());
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("<paint-sync-prompt> look"));

			WorldRuntime *const runtime     = runtimeForTest();
			const int           promptIndex = sizeToInt(runtime->lines().size()) - 1;
			QVERIFY(promptIndex >= 0);

			WorldRuntime::LineEntry compassLine;
			compassLine.text                                 = QStringLiteral("A <---(B)---> C");
			compassLine.flags                                = WorldRuntime::LineNote;
			compassLine.hardReturn                           = true;
			compassLine.time                                 = QDateTime::currentDateTime();
			compassLine.lineNumber                           = runtime->lines().constLast().lineNumber + 1;
			IndexedRingBuffer<WorldRuntime::LineEntry> lines = runtime->lines();
			lines.insert(lines.begin() + promptIndex, compassLine);
			runtime->replaceOutputLines(lines);

			QVERIFY(!nativeCanvas->grab().isNull());
			QVERIFY(nativeCanvas->property("qmud_native_plain_tail_lines")
			            .toStringList()
			            .contains(QStringLiteral("A <---(B)---> C")));
			QCoreApplication::processEvents();
			QTRY_COMPARE(view.m_pendingSemanticOutputRepaint, WorldView::SemanticOutputRepaint::None);
			QCOMPARE(nativeCanvas->property("qmud_native_plain_tail_lines").toStringList().constLast(),
			         QStringLiteral("<paint-sync-prompt> look"));
			resetTestState();
		}

		void nativeOutputRendererTrimIntoMergedHeadLineStaysIncremental()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("merge-a"), false);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("merge-b"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("merge-c"), true);
			QCoreApplication::processEvents();
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 2);
			QTRY_COMPARE(view.outputLines().value(0), QStringLiteral("merge-amerge-b"));
			QTRY_COMPARE(view.outputLines().value(1), QStringLiteral("merge-c"));
			const int rebuildsBefore = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			const int updatesBefore = nativeCanvas->property("qmud_native_cache_incremental_updates").toInt();

			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("2"));
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 2);
			QTRY_COMPARE(view.outputLines().value(0), QStringLiteral("merge-b"));
			QTRY_COMPARE(view.outputLines().value(1), QStringLiteral("merge-c"));
			const WorldView::NativeOutputRenderLines &renderLines = view.nativeOutputRenderLines();
			QVERIFY(renderLines.constFirst().text.constData() ==
			        runtimeForTest()->lines().constFirst().text.constData());
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(), rebuildsBefore);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_cache_incremental_updates").toInt() >
			            updatesBefore);
			resetTestState();
		}

		void nativeOutputRendererNonContiguousMergedHeadTrimStaysIncremental()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(3);
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("noncontig-merge-a");
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = false;
				entry.lineNumber = 10;
				restoredLines.push_back(entry);
			}
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("noncontig-merge-b");
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				entry.lineNumber = 20;
				restoredLines.push_back(entry);
			}
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("noncontig-merge-c");
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				entry.lineNumber = 30;
				restoredLines.push_back(entry);
			}
			runtimeForTest()->replaceOutputLines(restoredLines);
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 2);
			QTRY_COMPARE(view.outputLines().value(0), QStringLiteral("noncontig-merge-anoncontig-merge-b"));
			QTRY_COMPARE(view.outputLines().value(1), QStringLiteral("noncontig-merge-c"));
			const int rebuildsBefore = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			const int updatesBefore = nativeCanvas->property("qmud_native_cache_incremental_updates").toInt();

			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("2"));
			nativeCanvas->repaint();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 2);
			QTRY_COMPARE(view.outputLines().value(0), QStringLiteral("noncontig-merge-b"));
			QTRY_COMPARE(view.outputLines().value(1), QStringLiteral("noncontig-merge-c"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(), rebuildsBefore);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_cache_incremental_updates").toInt() >
			            updatesBefore);
			resetTestState();
		}

		void nativeOutputRendererDropsTrimmedHeadLinesIncrementally()
		{
			resetTestState();

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntime(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("trim-a"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("trim-b"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("trim-c"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 3);

			const int rebuildsBefore  = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			const int trimDropsBefore = nativeCanvas->property("qmud_native_cache_trim_drops").toInt();

			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("2"));
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 2);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(),
			             QStringLiteral("trim-c"));
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(), rebuildsBefore);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_cache_trim_drops").toInt() > trimDropsBefore);
			resetTestState();
		}

		void nativeOutputRendererTrimAppendKeepsLayoutMeasurementsLocal()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("160"));
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));

			WorldView view;
			view.resize(420, 360);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 160; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("trim-layout-%1 ").arg(i) + QString(180, QLatin1Char('z')), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const int lineCountBefore = nativeCanvas->property("qmud_native_plain_line_count").toInt();
			const int rowsBefore      = nativeCanvas->property("qmud_native_layout_row_measurements").toInt();
			const int rebuildsBefore  = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			QVERIFY(lineCountBefore > 40);
			QVERIFY(rowsBefore > 0);

			runtimeOutputForTest(view).appendOutputText(
			    QStringLiteral("trim-layout-tail ") + QString(180, QLatin1Char('q')), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const int rowsAfter = nativeCanvas->property("qmud_native_layout_row_measurements").toInt();
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(), rebuildsBefore);
			const int measuredDelta = rowsAfter - rowsBefore;
			QVERIFY2(
			    measuredDelta <= 64,
			    qPrintable(
			        QStringLiteral("Expected local layout remeasure only, delta=%1").arg(measuredDelta)));
			resetTestState();
		}

		void nativeOutputRendererHeadTrimKeepsLayoutGeometryAligned()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("12"));
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));

			WorldView view;
			view.resize(420, 360);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			QString firstRemainingHref;
			for (int i = 0; i < 12; ++i)
			{
				const QString lineText = QStringLiteral("trim-geometry-%1 ").arg(i, 2, 10, QLatin1Char('0')) +
				                         QString(190, QLatin1Char('g'));
				const QString href =
				    QStringLiteral("https://example.org/trim-geometry/%1").arg(i, 2, 10, QLatin1Char('0'));
				if (i == 1)
					firstRemainingHref = href;
				WorldRuntime::StyleSpan span;
				span.length     = boundedSizeToInt(lineText.size());
				span.actionType = WorldRuntime::ActionHyperlink;
				span.action     = href;
				runtimeForTest()->addLine(lineText, WorldRuntime::LineOutput, {span}, true);
			}

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *scrollBar = browser->verticalScrollBar();
			QVERIFY(scrollBar);
			scrollBar->setValue(0);
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 12);
			const int     rebuildsBefore  = nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt();
			const int     trimDropsBefore = nativeCanvas->property("qmud_native_cache_trim_drops").toInt();

			const QString tailText = QStringLiteral("trim-geometry-tail ") + QString(190, QLatin1Char('t'));
			WorldRuntime::StyleSpan tailSpan;
			tailSpan.length     = boundedSizeToInt(tailText.size());
			tailSpan.actionType = WorldRuntime::ActionHyperlink;
			tailSpan.action     = QStringLiteral("https://example.org/trim-geometry/tail");
			runtimeForTest()->addLine(tailText, WorldRuntime::LineOutput, {tailSpan}, true);

			scrollBar->setValue(0);
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 12);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_cache_full_rebuilds").toInt(), rebuildsBefore);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_cache_trim_drops").toInt() > trimDropsBefore);
			QVERIFY(!view.outputLines().contains(QStringLiteral("trim-geometry-00 ") +
			                                     QString(190, QLatin1Char('g'))));
			QVERIFY(view.outputLines().contains(QStringLiteral("trim-geometry-01 ") +
			                                    QString(190, QLatin1Char('g'))));

			const QPoint firstRemainingPoint = findHyperlinkPoint(view, *browser, firstRemainingHref);
			QVERIFY2(firstRemainingPoint.x() >= 0 && firstRemainingPoint.y() >= 0,
			         "Expected first remaining wrapped hyperlink to stay hittable after native head trim.");

			QSignalSpy activatedSpy(&view, &WorldView::hyperlinkActivated);
			QTest::mouseClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, firstRemainingPoint);
			QVERIFY(view.m_hyperlinkActivationTimer->isActive());
			view.dispatchPendingHyperlinkActivation();
			QCOMPARE(activatedSpy.count(), 1);
			QCOMPARE(QUrl::fromPercentEncoding(activatedSpy.at(0).at(0).toString().toUtf8()),
			         firstRemainingHref);

			resetTestState();
		}

		void nativeOutputRendererReusesLayoutCacheWithoutGeometryChanges()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));

			WorldView view;
			view.resize(420, 360);
			view.show();
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(
			    QStringLiteral("cache-row-") + QString(200, QLatin1Char('x')), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const int resetsBefore = nativeCanvas->property("qmud_native_layout_cache_resets").toInt();
			const int rowsBefore   = nativeCanvas->property("qmud_native_layout_row_measurements").toInt();
			QVERIFY(rowsBefore > 0);

			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_layout_cache_resets").toInt(), resetsBefore);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_layout_row_measurements").toInt(), rowsBefore);
			resetTestState();
		}

		void nativeOutputRendererKeepsLayoutCacheStableOnResizeWhenNativeWrapIsDisabled()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));

			WorldView view;
			view.resize(520, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(
			    QStringLiteral("resize-row-") + QString(220, QLatin1Char('y')), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			const int resetsBefore = nativeCanvas->property("qmud_native_layout_cache_resets").toInt();
			const int rowsBefore   = nativeCanvas->property("qmud_native_layout_row_measurements").toInt();

			view.resize(300, 360);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_layout_cache_resets").toInt(), resetsBefore);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_layout_row_measurements").toInt(), rowsBefore);
			resetTestState();
		}

		void nativeOutputRendererPaintsWhenScrollbackSplitIsActive()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));

			WorldView view;
			view.resize(640, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			for (int i = 0; i < 260; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("split-native-%1").arg(i), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *docBar = browser->verticalScrollBar();
			QVERIFY(docBar);
			QTRY_VERIFY(docBar->maximum() > docBar->minimum());
			const QPointF localPos(browser->viewport()->rect().center());
			const QPointF globalPos(browser->viewport()->mapToGlobal(localPos.toPoint()));
			for (int i = 0; i < 4 && !view.isScrollbackSplitActive(); ++i)
			{
				QWheelEvent wheelEvent(localPos, globalPos, QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
				                       Qt::NoModifier, Qt::NoScrollPhase, false);
				QCoreApplication::sendEvent(browser->viewport(), &wheelEvent);
				QCoreApplication::processEvents();
			}
			QTRY_VERIFY(view.isScrollbackSplitActive());

			nativeCanvas->setProperty("qmud_native_visual_row_count", -77);
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_VERIFY(nativeCanvas->property("qmud_native_visual_row_count").toInt() != -77);
			QTRY_VERIFY(nativeCanvas->property("qmud_native_visual_row_count").toInt() > 0);
			resetTestState();
		}

		void nativeOutputRendererWrapHandlesEdgeCases()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));

			WorldView view;
			view.resize(260, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			const QString styledWrapLine =
			    QStringLiteral("style-cross-wrap ") + QString(160, QLatin1Char('s'));
			QVector<WorldRuntime::StyleSpan> styledWrapSpans;
			WorldRuntime::StyleSpan          spanA;
			spanA.length = 37;
			spanA.fore   = QColor(QStringLiteral("#ffffff"));
			spanA.back   = QColor(QStringLiteral("#203060"));
			styledWrapSpans.push_back(spanA);
			WorldRuntime::StyleSpan spanB;
			spanB.length = 53;
			spanB.bold   = true;
			spanB.fore   = QColor(QStringLiteral("#80ff80"));
			styledWrapSpans.push_back(spanB);
			WorldRuntime::StyleSpan spanC;
			spanC.length = qMax(1, boundedSizeToInt(styledWrapLine.size()) - spanA.length - spanB.length);
			spanC.italic = true;
			spanC.fore   = QColor(QStringLiteral("#ffd080"));
			styledWrapSpans.push_back(spanC);
			runtimeOutputForTest(view).appendOutputTextStyled(styledWrapLine, styledWrapSpans, true);

			const QString unicodeLine =
			    QString::fromUtf8("Αλφα βήτα 世界🙂🙂🙂 unicode-wrap ") + QString(100, QLatin1Char('u'));
			const QString tabAndSpaceLine =
			    QStringLiteral("tabs\tand  spaces\tline ") + QString(80, QLatin1Char('t'));
			const QString longWordLine = QString(260, QLatin1Char('w'));

			runtimeOutputForTest(view).appendOutputText(unicodeLine, true);
			runtimeOutputForTest(view).appendOutputText(tabAndSpaceLine, true);
			runtimeOutputForTest(view).appendOutputText(longWordLine, true);
			runtimeOutputForTest(view).appendOutputText(QString(), true);

			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(), 5);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_visual_row_count").toInt(), 5);
			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_last_line").toString(), QString());

			const QStringList lines = view.outputLines();
			QVERIFY(lines.contains(styledWrapLine));
			QVERIFY(lines.contains(unicodeLine));
			QVERIFY(lines.contains(tabAndSpaceLine));
			QVERIFY(lines.contains(longWordLine));
			QVERIFY(lines.contains(QString()));
			resetTestState();
		}

		void nativeOutputRendererPreservesSelectionBoundsApis()
		{
			resetTestState();

			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("alpha"), false);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("beta"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("gamma delta"), true);
			QCoreApplication::processEvents();
			nativeCanvas->update();
			QCoreApplication::processEvents();

			view.setOutputSelection(2, 2, 1, 6);
			QCOMPARE(view.outputSelectionStartLine(), 2);
			QCOMPARE(view.outputSelectionEndLine(), 2);
			QCOMPARE(view.outputSelectionStartColumn(), 1);
			QCOMPARE(view.outputSelectionEndColumn(), 6);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("gamma"));

			view.setOutputSelection(1, 2, 6, 6);
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionEndLine(), 2);
			QCOMPARE(view.outputSelectionStartColumn(), 6);
			QCOMPARE(view.outputSelectionEndColumn(), 6);
			const QString crossLineSelection = view.outputSelectionText();
			QVERIFY(crossLineSelection.contains(QStringLiteral("beta")));
			QVERIFY(crossLineSelection.contains(QStringLiteral("gamma")));
			resetTestState();
		}

		void nativeOutputRendererPreservesInputSelectionColumnsForGetInfo()
		{
			resetTestState();

			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			view.setInputText(QStringLiteral("north"), true);

			QTextCursor cursor = input->textCursor();
			cursor.setPosition(3);
			input->setTextCursor(cursor);
			QCOMPARE(view.inputSelectionStartColumn(), 4);
			QCOMPARE(view.inputSelectionEndColumn(), 0);

			cursor.setPosition(1);
			cursor.setPosition(4, QTextCursor::KeepAnchor);
			input->setTextCursor(cursor);
			QCOMPARE(view.inputSelectionStartColumn(), 2);
			QCOMPARE(view.inputSelectionEndColumn(), 4);
			resetTestState();
		}

		void applyRuntimeSettingsPreservesSyntheticInputBreaks()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("keep_commands_on_same_line"), QStringLiteral("1"));
			runtimeForTest()->setCurrentActionSource(WorldRuntime::eUserTyping);

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.applyRuntimeSettings();

			view.echoInputText(QStringLiteral("look\r\n"));
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("The room is quiet."), true);

			const QStringList before = view.outputLines();
			const qsizetype   lookAt = before.indexOf(QStringLiteral("look"));
			QVERIFY(lookAt >= 0);
			QCOMPARE(before.value(lookAt + 1), QStringLiteral("The room is quiet."));

			view.applyRuntimeSettings();

			const QStringList after      = view.outputLines();
			const qsizetype   lookAfter  = after.indexOf(QStringLiteral("look"));
			const qsizetype   mergedLine = after.indexOf(QStringLiteral("lookThe room is quiet."));
			QVERIFY(lookAfter >= 0);
			QCOMPARE(after.value(lookAfter + 1), QStringLiteral("The room is quiet."));
			QCOMPARE(mergedLine, qsizetype{-1});

			resetTestState();
		}

		void keepCommandsOnSameLineConsumesPreviousLineBreak()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("keep_commands_on_same_line"), QStringLiteral("1"));
			WorldRuntime *const runtime = runtimeForTest();
			runtime->setCurrentActionSource(WorldRuntime::eUserTyping);

			WorldView view;
			setTestRuntime(view, runtime);
			view.applyRuntimeSettings();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("Ready."), true);
			view.echoInputText(QStringLiteral("look\r\n"));

			const QStringList lines      = view.outputLines();
			const qsizetype   mergedLine = lines.indexOf(QStringLiteral("Ready.look"));
			QVERIFY(mergedLine >= 0);
			QVERIFY(runtime->lines().size() >= 2);
			QVERIFY(!runtime->lines().at(0).hardReturn);
			QVERIFY(runtime->lines().at(1).hardReturn);

			resetTestState();
		}

		void keepCommandsOnSameLineRemainsMergedAfterCachePrimed()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("keep_commands_on_same_line"), QStringLiteral("1"));
			WorldRuntime *const runtime = runtimeForTest();
			runtime->setCurrentActionSource(WorldRuntime::eUserTyping);

			WorldView view;
			setTestRuntime(view, runtime);
			view.applyRuntimeSettings();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("Ready."), true);
			QCOMPARE(view.outputLines().last(), QStringLiteral("Ready."));

			view.echoInputText(QStringLiteral("look\r\n"));

			const QStringList lines      = view.outputLines();
			const qsizetype   mergedLine = lines.indexOf(QStringLiteral("Ready.look"));
			QVERIFY(mergedLine >= 0);
			QCOMPARE(lines.indexOf(QStringLiteral("Ready.")), qsizetype{-1});
			QVERIFY(runtime->lines().size() >= 2);
			QVERIFY(!runtime->lines().at(0).hardReturn);
			QVERIFY(runtime->lines().at(1).hardReturn);

			resetTestState();
		}

		void keepCommandsOnSameLineFinalizesEchoAfterOpenPrompt()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("keep_commands_on_same_line"), QStringLiteral("1"));
			WorldRuntime *const runtime = runtimeForTest();
			runtime->setCurrentActionSource(WorldRuntime::eUserTyping);

			WorldView view;
			setTestRuntime(view, runtime);
			view.applyRuntimeSettings();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("Prompt> "), false);
			QVERIFY(!runtime->lines().constLast().hardReturn);
			runtime->beginIncomingLineLuaContext(QStringLiteral("hidden callback state"),
			                                     WorldRuntime::LineOutput, {});
			QVERIFY(runtime->reserveIncomingLineLuaContextInBuffer());
			QVERIFY(runtime->hideBufferedIncomingLineLuaContextForReplacement());
			view.echoInputText(QStringLiteral("look\r\n"));

			QCOMPARE(view.outputLines().last(), QStringLiteral("Prompt> look"));
			QCOMPARE(runtime->lines().size(), 3);
			QVERIFY(!runtime->lines().at(0).hardReturn);
			QVERIFY((runtime->lines().at(1).flags & WorldRuntime::LineHidden) != 0);
			QVERIFY(runtime->lines().at(2).hardReturn);

			resetTestState();
		}

		void freezeStateSignalAndBufferedFlush()
		{
			WorldView  view;
			QSignalSpy freezeSpy(&view, &WorldView::freezeStateChanged);

			view.setFrozen(true);
			QCOMPARE(freezeSpy.count(), 1);
			QVERIFY(view.isFrozen());

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("frozen-line"), true);
			QVERIFY(!view.outputLines().contains(QStringLiteral("frozen-line")));

			view.setFrozen(false);
			QCOMPARE(freezeSpy.count(), 2);
			QVERIFY(!view.isFrozen());
			QVERIFY(view.outputLines().contains(QStringLiteral("frozen-line")));
		}

		void defaultFontsUseGlobalPreferences()
		{
			resetTestState();
			AppController app;

			setTestWorldAttribute(QStringLiteral("use_default_output_font"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("output_font_name"), QStringLiteral("WorldSpecificOutput"));
			setTestWorldAttribute(QStringLiteral("output_font_height"), QStringLiteral("27"));
			setTestWorldAttribute(QStringLiteral("output_font_weight"), QStringLiteral("700"));
			setTestWorldAttribute(QStringLiteral("output_font_charset"), QStringLiteral("1"));

			setTestWorldAttribute(QStringLiteral("use_default_input_font"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("input_font_name"), QStringLiteral("WorldSpecificInput"));
			setTestWorldAttribute(QStringLiteral("input_font_height"), QStringLiteral("29"));
			setTestWorldAttribute(QStringLiteral("input_font_weight"), QStringLiteral("300"));
			setTestWorldAttribute(QStringLiteral("input_font_italic"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("input_font_charset"), QStringLiteral("1"));

			app.setGlobalOptionString(QStringLiteral("DefaultOutputFont"),
			                          QStringLiteral("DejaVu Sans Mono"));
			app.setGlobalOptionInt(QStringLiteral("DefaultOutputFontHeight"), 13);
			app.setGlobalOptionInt(QStringLiteral("DefaultOutputFontCharset"), 1);
			app.setGlobalOptionString(QStringLiteral("DefaultInputFont"), QStringLiteral("DejaVu Sans Mono"));
			app.setGlobalOptionInt(QStringLiteral("DefaultInputFontHeight"), 15);
			app.setGlobalOptionInt(QStringLiteral("DefaultInputFontWeight"), 700);
			app.setGlobalOptionInt(QStringLiteral("DefaultInputFontItalic"), 1);
			app.setGlobalOptionInt(QStringLiteral("DefaultInputFontCharset"), 1);

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());

			const QFont outputFont = view.outputFont();
			QCOMPARE(outputFont.pointSize(), 13);
			QCOMPARE(outputFont.weight(), QFont::Normal);
			QVERIFY(!outputFont.italic());

			const QList<QPlainTextEdit *> inputEdits = view.findChildren<QPlainTextEdit *>();
			QVERIFY(!inputEdits.isEmpty());
			const QFont inputFont = inputEdits.first()->font();
			QCOMPARE(inputFont.pointSize(), 15);
			QCOMPARE(inputFont.weight(), QFont::Bold);
			QVERIFY(inputFont.italic());

			resetTestState();
		}

		void tabCompletionCyclesUpwardAndResetsOnNonTabKey()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("tab_completion_space"), QStringLiteral("0"));

			WorldRuntime *const runtime = runtimeForTest();
			runtime->addLine(QStringLiteral("stamina"), WorldRuntime::LineOutput);
			runtime->addLine(QStringLiteral("starlight"), WorldRuntime::LineOutput);
			runtime->addLine(QStringLiteral("starch"), WorldRuntime::LineOutput);

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtime);
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();

			view.setInputText(QStringLiteral("sta"), true);
			QTextCursor cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);

			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("starch"));

			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("starlight"));

			QTest::keyClick(input, Qt::Key_Left);

			view.setInputText(QStringLiteral("sta"), true);
			cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);

			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("starch"));

			resetTestState();
		}

		void tabCompletionSkipsDuplicateMatchesWithinCycleAndResetsAfterTyping()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("tab_completion_space"), QStringLiteral("0"));

			WorldRuntime *const runtime = runtimeForTest();
			runtime->addLine(QStringLiteral("stamina"), WorldRuntime::LineOutput);
			runtime->addLine(QStringLiteral("starch"), WorldRuntime::LineOutput);
			runtime->addLine(QStringLiteral("starch"), WorldRuntime::LineOutput);

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtime);
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();

			view.setInputText(QStringLiteral("sta"), true);
			QTextCursor cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);

			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("starch"));

			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("stamina"));

			QTest::keyClick(input, Qt::Key_A, Qt::ControlModifier);
			QTest::keyClicks(input, QStringLiteral("sta"));
			cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);

			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("starch"));

			resetTestState();
		}

		void tabCompletionCanExcludeEveryAsciiSymbolPrefixAndSuffix()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("tab_completion_space"), QStringLiteral("0"));

			WorldRuntime *const runtime = runtimeForTest();
			runtime->addLine(QStringLiteral("PlayerTwo!"), WorldRuntime::LineOutput);
			runtime->addLine(QStringLiteral("PlayerOne:"), WorldRuntime::LineOutput);
			const QString symbols = QStringLiteral("!@#$%^&*()_+-=[]{};:\"',./<>?`~\\|");
			QCOMPARE(symbols.size(), 32);
			for (int index = 0; index < symbols.size(); ++index)
			{
				const QString completion =
				    QStringLiteral("Suffix%1Value").arg(index, 2, 10, QLatin1Char('0'));
				runtime->addLine(completion + symbols.at(index), WorldRuntime::LineOutput);
			}

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntime(view, runtime);
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();

			for (const QChar prefix : symbols)
			{
				const QString prefixText(prefix);
				view.setInputText(prefixText + QStringLiteral("play"), true);
				QTextCursor cursor = input->textCursor();
				cursor.movePosition(QTextCursor::End);
				input->setTextCursor(cursor);

				QTest::keyClick(input, Qt::Key_Tab);
				QCOMPARE(view.inputText(), prefixText + QStringLiteral("PlayerOne"));
			}

			view.setInputText(QStringLiteral("@play"), true);
			QTextCursor cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);
			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("@PlayerOne"));
			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("@PlayerTwo"));

			for (int index = 0; index < symbols.size(); ++index)
			{
				const QString completion =
				    QStringLiteral("Suffix%1Value").arg(index, 2, 10, QLatin1Char('0'));
				view.setInputText(completion.chopped(1).toLower(), true);
				cursor = input->textCursor();
				cursor.movePosition(QTextCursor::End);
				input->setTextCursor(cursor);

				QTest::keyClick(input, Qt::Key_Tab);
				QCOMPARE(view.inputText(), completion);
			}

			runtime->setWorldAttribute(QStringLiteral("tab_completion_excludes_symbol_prefix"),
			                           QStringLiteral("0"));
			view.setInputText(QStringLiteral("@play"), true);
			cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);
			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("@play"));

			runtime->setWorldAttribute(QStringLiteral("tab_completion_excludes_symbol_prefix"),
			                           QStringLiteral("1"));
			runtime->setWorldAttribute(QStringLiteral("tab_completion_excludes_symbol_suffix"),
			                           QStringLiteral("0"));
			view.setInputText(QStringLiteral("@play"), true);
			cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);
			QTest::keyClick(input, Qt::Key_Tab);
			QCOMPARE(view.inputText(), QStringLiteral("@PlayerOne:"));

			resetTestState();
		}

		void outputFindNoMatchReturnsWithoutHanging()
		{
			resetTestState();
			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("Alpha beta gamma"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("ZZZ"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    {
				    auto *messageBox = qobject_cast<const QMessageBox *>(dialog);
				    if (!messageBox)
					    return false;
				    return messageBox->windowTitle() == QStringLiteral("Find");
			    },
			    [&view](const QDialog *dialog)
			    {
				    runtimeOutputForTest(view).appendOutputText(QStringLiteral("ZZZ arrived"), true);
				    QMetaObject::invokeMethod(const_cast<QDialog *>(dialog), "accept", Qt::QueuedConnection);
			    });

			QElapsedTimer timer;
			timer.start();
			QVERIFY(!view.doOutputFind(false));
			QVERIFY2(timer.elapsed() < 1000, "Output find should return promptly for no-match searches.");
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("ZZZ"));

			resetTestState();
		}

		void outputFindUsesRenderedBufferCoordinates()
		{
			resetTestState();

			runtimeForTest()->addLine(QStringLiteral("xxxxxnew staff"), WorldRuntime::LineOutput);

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("new"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("new"));

			resetTestState();
		}

		void outputFindPreservesLeadingAndTrailingWhitespace()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("backstreet street and pottery pot "),
			                                            true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral(" street"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral(" street"));

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("pot "));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("pot "));

			resetTestState();
		}

		void outputFindSelectsExistingTextWhenDialogOpens()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("Alpha beta gamma"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("beta"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });
			QVERIFY(view.doOutputFind(false));

			bool inspected = false;
			bool selected  = false;
			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [&inspected, &selected](const QDialog *dialog)
			    {
				    inspected = true;
				    if (auto *combo = dialog->findChild<QComboBox *>())
				    {
					    if (QLineEdit *edit = combo->lineEdit())
						    selected = edit->selectedText() == QStringLiteral("beta");
				    }
				    QMetaObject::invokeMethod(const_cast<QDialog *>(dialog), "reject", Qt::QueuedConnection);
			    });

			QVERIFY(!view.doOutputFind(false));
			QVERIFY(inspected);
			QVERIFY(selected);

			resetTestState();
		}

		void nativeOutputRendererFindUsesRenderedBufferCoordinates()
		{
			resetTestState();

			runtimeForTest()->addLine(QStringLiteral("xxxxxnew staff"), WorldRuntime::LineOutput);

			WorldView view;
			view.resize(720, 420);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);
			nativeCanvas->update();
			QCoreApplication::processEvents();

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("new"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("new"));
			QVERIFY(view.outputSelectionStartLine() >= 1);
			QVERIFY(view.outputSelectionStartColumn() >= 1);
			resetTestState();
		}

		void outputFindAnnouncesSelectedResultToQtAccessibility()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 30; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("find-accessible-fill-before-%1").arg(i), true);
			const QString targetLine = QStringLiteral("prefix search-target-word suffix");
			runtimeOutputForTest(view).appendOutputText(targetLine, true);
			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("find-accessible-fill-after-%1").arg(i), true);
			QCoreApplication::processEvents();

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			const QString targetText  = QStringLiteral("search-target-word");
			const QString outputText  = textInterface->text(0, textInterface->characterCount());
			const int     targetStart = stringIndexToInt(outputText.indexOf(targetText));
			QVERIFY(targetStart >= 0);
			const int targetEnd = targetStart + sizeToInt(targetText.size());

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [targetText](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(targetText);
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			ScopedAccessibleUpdateCapture capture;
			QVERIFY(view.doOutputFind(false));
			QCoreApplication::processEvents();

			QCOMPARE(view.outputSelectionText(), targetText);
			int                        canvasCursorEventCount = 0;
			AccessibleTextCursorRecord lastCanvasCursorRecord;
			for (const AccessibleTextCursorRecord &record : g_accessibleTextCursorRecords)
			{
				if (record.object != canvas)
					continue;
				++canvasCursorEventCount;
				lastCanvasCursorRecord = record;
			}
			QCOMPARE(canvasCursorEventCount, 1);
			QCOMPARE(lastCanvasCursorRecord.position, targetStart);
			QCOMPARE(textInterface->cursorPosition(), targetStart);
			int                           canvasSelectionEventCount = 0;
			AccessibleTextSelectionRecord lastCanvasSelectionRecord;
			for (const AccessibleTextSelectionRecord &record : g_accessibleTextSelectionRecords)
			{
				if (record.object != canvas)
					continue;
				++canvasSelectionEventCount;
				lastCanvasSelectionRecord = record;
			}
			QCOMPARE(canvasSelectionEventCount, 1);
			QCOMPARE(lastCanvasSelectionRecord.start, targetStart);
			QCOMPARE(lastCanvasSelectionRecord.end, targetEnd);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 1);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleAnnouncementRecords.constLast().message, targetLine);
			int canvasInsertEventCount = 0;
			for (const AccessibleTextInsertRecord &record : g_accessibleTextInsertRecords)
			{
				if (record.object == canvas)
					++canvasInsertEventCount;
			}
			QCOMPARE(canvasInsertEventCount, 0);
			int canvasUpdateEventCount = 0;
			for (const AccessibleTextUpdateRecord &record : g_accessibleTextUpdateRecords)
			{
				if (record.object == canvas)
					++canvasUpdateEventCount;
			}
			QCOMPARE(canvasUpdateEventCount, 0);

			const int reviewCursorAfterClear = view.accessibleOutputReviewCursorPositionForTopPane();
			QVERIFY(reviewCursorAfterClear >= 0);
			QVERIFY(reviewCursorAfterClear != targetStart);
			g_accessibleTextCursorRecords.clear();
			g_accessibleTextSelectionRecords.clear();
			g_accessibleAnnouncementRecords.clear();
			view.clearNativeOutputSelection(true);
			QCoreApplication::processEvents();

			QVERIFY(view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QCOMPARE(view.m_accessibleOutputReviewTargetKind,
			         WorldView::AccessibleOutputReviewTargetKind::SplitTopPane);
			QCOMPARE(textInterface->cursorPosition(), reviewCursorAfterClear);
			QTRY_COMPARE(g_accessibleTextCursorRecords.size(), 1);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextCursorRecords.constLast().position, reviewCursorAfterClear);
			QTRY_COMPARE(g_accessibleTextSelectionRecords.size(), 1);
			QCOMPARE(g_accessibleTextSelectionRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextSelectionRecords.constLast().start, reviewCursorAfterClear);
			QCOMPARE(g_accessibleTextSelectionRecords.constLast().end, reviewCursorAfterClear);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);

			resetTestState();
		}

		/** @brief Exercises both muted output speech backends. */
		void outputFindSeedsKeyboardReviewWithMutedSpeech_data()
		{
			QTest::addColumn<bool>("mushReader");
			QTest::addColumn<bool>("zeroWidth");
			QTest::newRow("qt-accessibility") << false << false;
			QTest::newRow("mushreader") << true << false;
			QTest::newRow("zero-width-match") << false << true;
		}

		/** @brief Verifies that a muted Find seeds keyboard review without speaking the match. */
		void outputFindSeedsKeyboardReviewWithMutedSpeech()
		{
			QFETCH(bool, mushReader);
			QFETCH(bool, zeroWidth);
			resetTestState();
			qmudInstallWorldOutputAccessibility();
			QVector<QMudNativePluginRegistry::TestSpeechEvent> speechEvents;
			const ScopedTestStateReset                         resetState;
			QMudNativePluginRegistry::setTestSpeechSink(
			    [&speechEvents](const QMudNativePluginRegistry::TestSpeechEvent &event)
			    { speechEvents.push_back(event); });
			if (mushReader)
			{
				setFakeMushReaderLiveSpeechOwner(true);
				QVERIFY(QMudNativePluginRegistry::handleMushReaderCommand(runtimeForTest(),
				                                                          QStringLiteral("tts")));
				QVERIFY(!runtimeForTest()->isMushReaderSpeechEnabled());
			}
			else
				setTestQtAccessibilitySpeechEnabled(false);

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 30; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("find-muted-fill-before-%1").arg(i), true);
			const QString targetLine = QStringLiteral("prefix muted-search-target suffix");
			runtimeOutputForTest(view).appendOutputText(targetLine, true);
			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("find-muted-fill-after-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			const QString targetText = QStringLiteral("muted-search-target");
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [targetText, zeroWidth](const QDialog *dialog)
			    {
				    if (auto *regexp = findCheckBoxByText(*dialog, QStringLiteral("Regular expression")))
					    regexp->setChecked(zeroWidth);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(zeroWidth ? QStringLiteral("(?=%1)").arg(targetText)
						                                : targetText);
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			speechEvents.clear();
			ScopedAccessibleUpdateCapture capture;
			QVERIFY(view.doOutputFind(false));
			QCoreApplication::processEvents();

			QCOMPARE(view.outputSelectionText(), zeroWidth ? QString() : targetText);
			int canvasCursorEventCount = 0;
			for (const AccessibleTextCursorRecord &record : g_accessibleTextCursorRecords)
			{
				if (record.object == canvas)
					++canvasCursorEventCount;
			}
			QCOMPARE(canvasCursorEventCount, 0);
			int canvasSelectionEventCount = 0;
			for (const AccessibleTextSelectionRecord &record : g_accessibleTextSelectionRecords)
			{
				if (record.object == canvas)
					++canvasSelectionEventCount;
			}
			QCOMPARE(canvasSelectionEventCount, 0);
			int canvasInsertEventCount = 0;
			for (const AccessibleTextInsertRecord &record : g_accessibleTextInsertRecords)
			{
				if (record.object == canvas)
					++canvasInsertEventCount;
			}
			QCOMPARE(canvasInsertEventCount, 0);
			int canvasUpdateEventCount = 0;
			for (const AccessibleTextUpdateRecord &record : g_accessibleTextUpdateRecords)
			{
				if (record.object == canvas)
					++canvasUpdateEventCount;
			}
			QCOMPARE(canvasUpdateEventCount, 0);
			int canvasAnnouncementEventCount = 0;
			for (const AccessibleAnnouncementRecord &record : g_accessibleAnnouncementRecords)
			{
				if (record.object == canvas)
					++canvasAnnouncementEventCount;
			}
			QCOMPARE(canvasAnnouncementEventCount, 0);

			QPlainTextEdit *const input = view.inputEditor();
			QVERIFY(input);
			QVERIFY(view.m_outputKeyboardReview && view.m_outputKeyboardReview->pendingFind);
			const auto    &lines              = view.nativeOutputRenderLines();
			const int      previousLineOffset = view.accessibleOutputOffsetForLine(lines, 29);
			constexpr auto modifiers          = Qt::ControlModifier | Qt::MetaModifier | Qt::ShiftModifier;
			QTest::keyClick(input, Qt::Key_Up, modifiers);
			QCOMPARE(textInterface->cursorPosition(), previousLineOffset);
			QVERIFY(view.m_outputKeyboardReview && !view.m_outputKeyboardReview->pendingFind);
			QVERIFY(g_accessibleAnnouncementRecords.isEmpty());
			QVERIFY(speechEvents.isEmpty());
		}

		void outputFindUsesMushReaderSpeechForSelectedResultWhenItOwnsOutput()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();
			setFakeMushReaderLiveSpeechOwner(true);
			QVector<QMudNativePluginRegistry::TestSpeechEvent> speechEvents;
			const ScopedTestStateReset                         resetState;
			QMudNativePluginRegistry::setTestSpeechSink(
			    [&speechEvents](const QMudNativePluginRegistry::TestSpeechEvent &event)
			    { speechEvents.push_back(event); });

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			for (int i = 0; i < 30; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("find-mushreader-fill-before-%1").arg(i), true);
			const QString targetLine = QStringLiteral("prefix mushreader-search-target suffix");
			runtimeOutputForTest(view).appendOutputText(targetLine, true);
			for (int i = 0; i < 220; ++i)
				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("find-mushreader-fill-after-%1").arg(i), true);
			QCoreApplication::processEvents();
			speechEvents.clear();

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			const QString targetText  = QStringLiteral("mushreader-search-target");
			const QString outputText  = textInterface->text(0, textInterface->characterCount());
			const int     targetStart = stringIndexToInt(outputText.indexOf(targetText));
			QVERIFY(targetStart >= 0);
			const int targetEnd = targetStart + sizeToInt(targetText.size());

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [targetText](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(targetText);
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			ScopedAccessibleUpdateCapture capture;
			QVERIFY(view.doOutputFind(false));
			QCoreApplication::processEvents();

			QCOMPARE(view.outputSelectionText(), targetText);
			int                        canvasCursorEventCount = 0;
			AccessibleTextCursorRecord lastCanvasCursorRecord;
			for (const AccessibleTextCursorRecord &record : g_accessibleTextCursorRecords)
			{
				if (record.object != canvas)
					continue;
				++canvasCursorEventCount;
				lastCanvasCursorRecord = record;
			}
			QCOMPARE(canvasCursorEventCount, 1);
			QCOMPARE(lastCanvasCursorRecord.position, targetStart);
			QCOMPARE(textInterface->cursorPosition(), targetStart);
			int                           canvasSelectionEventCount = 0;
			AccessibleTextSelectionRecord lastCanvasSelectionRecord;
			for (const AccessibleTextSelectionRecord &record : g_accessibleTextSelectionRecords)
			{
				if (record.object != canvas)
					continue;
				++canvasSelectionEventCount;
				lastCanvasSelectionRecord = record;
			}
			QCOMPARE(canvasSelectionEventCount, 1);
			QCOMPARE(lastCanvasSelectionRecord.start, targetStart);
			QCOMPARE(lastCanvasSelectionRecord.end, targetEnd);
			QCOMPARE(g_accessibleAnnouncementRecords.size(), 0);
			QCOMPARE(speechEvents.size(), 1);
			QCOMPARE(speechEvents.constLast().text, targetLine);
			QVERIFY(speechEvents.constLast().interrupt);
		}

		void outputFindAnnouncesVisibleTailResultWithoutStaleReviewCursor()
		{
			resetTestState();
			qmudInstallWorldOutputAccessibility();

			WorldView view;
			view.resize(720, 360);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("visible-tail-filler"), true);
			const QString targetLine = QStringLiteral("prefix visible-tail-search-target suffix");
			runtimeOutputForTest(view).appendOutputText(targetLine, true);
			QCoreApplication::processEvents();

			QWidget *canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(canvas);
			QVERIFY(accessible);
			QAccessibleTextInterface *textInterface = accessible->textInterface();
			QVERIFY(textInterface);
			const QString targetText  = QStringLiteral("visible-tail-search-target");
			const QString outputText  = textInterface->text(0, textInterface->characterCount());
			const int     targetStart = stringIndexToInt(outputText.indexOf(targetText));
			QVERIFY(targetStart >= 0);
			const int targetEnd = targetStart + sizeToInt(targetText.size());
			QVERIFY(!view.isScrollbackSplitActive());
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [targetText](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(targetText);
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			ScopedAccessibleUpdateCapture capture;
			QVERIFY(view.doOutputFind(false));
			QCoreApplication::processEvents();

			QCOMPARE(view.outputSelectionText(), targetText);
			QVERIFY(!view.isScrollbackSplitActive());
			QVERIFY(view.m_accessibleOutputReviewActive);
			QCOMPARE(textInterface->cursorPosition(), targetStart);
			int                        canvasCursorEventCount = 0;
			AccessibleTextCursorRecord lastCanvasCursorRecord;
			for (const AccessibleTextCursorRecord &record : g_accessibleTextCursorRecords)
			{
				if (record.object != canvas)
					continue;
				++canvasCursorEventCount;
				lastCanvasCursorRecord = record;
			}
			QCOMPARE(canvasCursorEventCount, 1);
			QCOMPARE(lastCanvasCursorRecord.position, targetStart);
			int                           canvasSelectionEventCount = 0;
			AccessibleTextSelectionRecord lastCanvasSelectionRecord;
			for (const AccessibleTextSelectionRecord &record : g_accessibleTextSelectionRecords)
			{
				if (record.object != canvas)
					continue;
				++canvasSelectionEventCount;
				lastCanvasSelectionRecord = record;
			}
			QCOMPARE(canvasSelectionEventCount, 1);
			QCOMPARE(lastCanvasSelectionRecord.start, targetStart);
			QCOMPARE(lastCanvasSelectionRecord.end, targetEnd);
			int                          canvasAnnouncementEventCount = 0;
			AccessibleAnnouncementRecord lastCanvasAnnouncementRecord;
			for (const AccessibleAnnouncementRecord &record : g_accessibleAnnouncementRecords)
			{
				if (record.object != canvas)
					continue;
				++canvasAnnouncementEventCount;
				lastCanvasAnnouncementRecord = record;
			}
			QCOMPARE(canvasAnnouncementEventCount, 1);
			QCOMPARE(lastCanvasAnnouncementRecord.message, targetLine);

			g_accessibleTextSelectionRecords.clear();
			view.clearNativeOutputSelection(true);
			QCoreApplication::processEvents();

			QVERIFY(!view.m_accessibleOutputReviewActive);
			QCOMPARE(textInterface->cursorPosition(), textInterface->characterCount());
			QTRY_COMPARE(g_accessibleTextSelectionRecords.size(), 1);
			QCOMPARE(g_accessibleTextSelectionRecords.constLast().object, canvas);
			QCOMPARE(g_accessibleTextSelectionRecords.constLast().start, textInterface->characterCount());
			QCOMPARE(g_accessibleTextSelectionRecords.constLast().end, textInterface->characterCount());

			resetTestState();
		}

		void outputFindAgainKeepsDirectionFromInitialSearch()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("This is new sample output"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("Read the New sample instructions"),
			                                            true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("new"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("New"));

			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("new"));

			resetTestState();
		}

		void outputFindAgainKeepsDownDirectionFromInitialSearch()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("new sample output"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("Read the New sample instructions"),
			                                            true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *down = findRadioButtonByText(*dialog, QStringLiteral("Down")))
					    down->setChecked(true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("new"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("new"));

			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("New"));

			resetTestState();
		}

		void outputFindAgainAdvancesToNextMatchOnSameLine()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("new new"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *down = findRadioButtonByText(*dialog, QStringLiteral("Down")))
					    down->setChecked(true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("new"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("new"));
			const int firstLine  = view.outputSelectionStartLine();
			const int firstStart = view.outputSelectionStartColumn();
			QVERIFY(firstLine >= 0);
			QVERIFY(firstStart >= 1);

			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("new"));
			QCOMPARE(view.outputSelectionStartLine(), firstLine);
			QVERIFY(view.outputSelectionStartColumn() > firstStart);

			resetTestState();
		}

		void outputFindAgainTracksBackwardCursorAcrossHeadTrim()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("3"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target oldest"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target middle"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target newest"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartLine(), 3);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("new tail"), true);
			QCoreApplication::processEvents();
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionStartLine(), 1);

			resetTestState();
		}

		void outputFindAgainTracksForwardCursorAcrossHeadTrim()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("3"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("old filler"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target first"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target second"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *down = findRadioButtonByText(*dialog, QStringLiteral("Down")))
					    down->setChecked(true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartLine(), 2);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("new tail"), true);
			QCoreApplication::processEvents();
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionStartLine(), 2);

			resetTestState();
		}

		void outputFindAgainTracksSameLineMatchesAcrossHeadTrim()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("3"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("old filler"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target target"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("tail filler"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			const int secondMatchColumn = view.outputSelectionStartColumn();
			QCOMPARE(view.outputSelectionStartLine(), 2);

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("new tail"), true);
			QCoreApplication::processEvents();
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QVERIFY(view.outputSelectionStartColumn() < secondMatchColumn);

			resetTestState();
		}

		void outputFindAgainTracksSameSourceTextReplacement()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->beginIncomingLineLuaContext(QStringLiteral("target target"), WorldRuntime::LineOutput,
			                                     {});
			QVERIFY(runtime->reserveIncomingLineLuaContextInBuffer());

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartColumn(), 8);
			QVERIFY(runtime->updateBufferedIncomingLineLuaContext(QStringLiteral("prefix target target"),
			                                                      WorldRuntime::LineOutput, {}));
			QCOMPARE(view.outputSelectionStartColumn(), 15);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 8);

			runtime->endIncomingLineLuaContext();
			resetTestState();
		}

		void outputFindAgainTracksForwardSameSourceTextReplacement()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->beginIncomingLineLuaContext(QStringLiteral("target target"), WorldRuntime::LineOutput,
			                                     {});
			QVERIFY(runtime->reserveIncomingLineLuaContextInBuffer());

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *down = findRadioButtonByText(*dialog, QStringLiteral("Down")))
					    down->setChecked(true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartColumn(), 1);
			QVERIFY(runtime->updateBufferedIncomingLineLuaContext(QStringLiteral("prefix target target"),
			                                                      WorldRuntime::LineOutput, {}));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 8);
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 15);

			runtime->endIncomingLineLuaContext();
			resetTestState();
		}

		void outputFindAgainTracksExactCompositeSourceAcrossSplit()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtime->addLine(QStringLiteral("target first "), WorldRuntime::LineOutput, {}, false);
			runtime->addLine(QStringLiteral("target second"), WorldRuntime::LineOutput, {}, true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionStartColumn(), 14);

			const qint64 firstLineNumber = runtime->lines().constFirst().lineNumber;
			runtime->beginOutputViewMutationBatch();
			QVERIFY(runtime->writeLuaCallbackOutputAtLineAnchor(
			    firstLineNumber, 1, 1, false, QStringLiteral("separator"), WorldRuntime::LineNote, {}, true));
			runtime->endOutputViewMutationBatch();

			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartLine(), 2);
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionStartColumn(), 1);

			resetTestState();
		}

		void outputFindAgainTracksTimestampPrefixRebuild()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target target"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			setTestWorldAttribute(QStringLiteral("timestamp_output"), QStringLiteral("[stamp] "));
			view.applyRuntimeSettings();
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 16);
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 9);

			resetTestState();
		}

		void outputFindAgainTracksRepeatedTextAcrossMatchingTimestampPrefix()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target target"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartColumn(), 8);
			setTestWorldAttribute(QStringLiteral("timestamp_output"), QStringLiteral("target "));
			view.applyRuntimeSettings();
			QCOMPARE(view.outputSelectionStartColumn(), 15);
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 8);

			resetTestState();
		}

		void outputFindAgainTracksSameLineMatchesWhenCompositeHeadPrefixIsTrimmed()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("3"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeForTest()->addLine(QStringLiteral("removed prefix "), WorldRuntime::LineOutput, false);
			runtimeForTest()->addLine(QStringLiteral("target target"), WorldRuntime::LineOutput, true);
			runtimeForTest()->addLine(QStringLiteral("tail filler"), WorldRuntime::LineOutput, true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			const int secondMatchColumn = view.outputSelectionStartColumn();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("new tail"), true);
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QVERIFY(view.outputSelectionStartColumn() < secondMatchColumn);

			resetTestState();
		}

		void outputFindAgainTransformsRemovedCursorGapBackwardAcrossRuntimeRestitch()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target oldest"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("tail filler"), true);
			view.updatePartialOutputText(QStringLiteral("target partial"));

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			view.clearPartialOutput();

			const qint64 anchorLineNumber = runtime->lines().constFirst().lineNumber;
			runtime->beginOutputViewMutationBatch();
			QVERIFY(runtime->writeLuaCallbackOutputAtLineAnchor(
			    anchorLineNumber, 1, 1, false,
			    QStringLiteral("insert filler 1\ntarget inserted\ninsert filler 2"), WorldRuntime::LineNote,
			    {}, true));
			runtime->endOutputViewMutationBatch();
			QCoreApplication::processEvents();

			QCOMPARE(view.outputLines(),
			         QStringList({QStringLiteral("target oldest"), QStringLiteral("insert filler 1"),
			                      QStringLiteral("target inserted"), QStringLiteral("insert filler 2"),
			                      QStringLiteral("tail filler")}));
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionStartLine(), 3);
			QCOMPARE(view.outputSelectionStartColumn(), 1);
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));

			resetTestState();
		}

		void outputFindAgainTransformsRemovedCursorGapForwardAcrossRuntimeRestitch()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("first filler"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("tail filler"), true);
			view.updatePartialOutputText(QStringLiteral("target partial"));

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *down = findRadioButtonByText(*dialog, QStringLiteral("Down")))
					    down->setChecked(true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			view.clearPartialOutput();

			const qint64 anchorLineNumber = runtime->lines().constFirst().lineNumber;
			runtime->beginOutputViewMutationBatch();
			QVERIFY(runtime->writeLuaCallbackOutputAtLineAnchor(
			    anchorLineNumber, 1, 1, false,
			    QStringLiteral("insert filler 1\ninsert filler 2\ntarget before gap"), WorldRuntime::LineNote,
			    {}, true));
			runtime->endOutputViewMutationBatch();
			static_cast<void>(view.nativeOutputRenderLines());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target after gap"), true);

			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartLine(), sizeToInt(view.nativeOutputRenderLines().size()));

			resetTestState();
		}

		void outputFindUsesOutputAppendedWhileDialogIsOpen()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("old filler"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [&view](const QDialog *dialog)
			    {
				    runtimeOutputForTest(view).appendOutputText(QStringLiteral("new dialog target"), true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("dialog target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("dialog target"));
			QCOMPARE(view.outputSelectionStartLine(), 2);

			resetTestState();
		}

		void outputFindAgainTracksPartialLineReplacement()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.updatePartialOutputText(QStringLiteral("target target"));

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			const int secondMatchColumn = view.outputSelectionStartColumn();

			view.updatePartialOutputText(QStringLiteral("target target appended"));
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QVERIFY(view.outputSelectionStartColumn() < secondMatchColumn);

			resetTestState();
		}

		void outputFindAgainTracksRepeatedPartialTextGrowth()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.updatePartialOutputText(QStringLiteral("target target"));

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartColumn(), 8);
			view.updatePartialOutputText(QStringLiteral("target target target"));

			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 8);
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartColumn(), 1);

			resetTestState();
		}

		void outputFindAgainTracksPartialLineNormalCompletion()
		{
			resetTestState();

			WorldRuntime *const   runtime = runtimeForTest();
			WorldView             view;
			WorldCommandProcessor processor;
			setTestRuntime(view, runtime);
			processor.setView(&view);
			processor.setRuntime(runtime);
			runtime->setCommandProcessor(&processor);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLinePartialReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLinePartialReceived);

			runtime->receiveRawData(QByteArrayLiteral("target target"));
			QTRY_COMPARE(view.outputLines().constLast(), QStringLiteral("target target"));

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartColumn(), 8);

			runtime->receiveRawData(QByteArrayLiteral("\n"));
			QTRY_COMPARE(runtime->lines().size(), qsizetype{1});
			QTRY_COMPARE(view.outputLines().constLast(), QStringLiteral("target target"));

			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionStartColumn(), 1);

			runtime->setCommandProcessor(nullptr);
			processor.setRuntime(nullptr);
			resetTestState();
		}

		void outputFindAgainDoesNotConflateSuccessivePartialLines()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.updatePartialOutputText(QStringLiteral("target old partial"));

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *down = findRadioButtonByText(*dialog, QStringLiteral("Down")))
					    down->setChecked(true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			view.clearPartialOutput();
			view.updatePartialOutputText(QStringLiteral("target new partial"));
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartLine(), 1);
			QCOMPARE(view.outputSelectionStartColumn(), 1);

			resetTestState();
		}

		void outputFindAgainResolvesCursorAcrossPresentationRebuild()
		{
			resetTestState();

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntimeObserver(view, runtime);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target first"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target second"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionStartLine(), 2);

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(runtime->lines().size());
			for (const WorldRuntime::LineEntry &line : runtime->lines())
				restoredLines.push_back(line);
			runtime->replaceOutputLines(restoredLines);
			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionStartLine(), 1);

			resetTestState();
		}

		void outputFindAgainStartsFreshAfterRuntimeRebind()
		{
			resetTestState();

			WorldRuntime *const firstRuntime  = runtimeForTest();
			WorldRuntime *const secondRuntime = runtimeForTest(2);
			WorldView           view;
			setTestRuntimeObserver(view, firstRuntime);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target first"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("target second"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("target"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			secondRuntime->replaceOutputLines(QVector<WorldRuntime::LineEntry>{});
			secondRuntime->addLine(QStringLiteral("target rebound"), WorldRuntime::LineOutput, true);
			setTestRuntimeObserver(view, secondRuntime);

			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("target"));
			QCOMPARE(view.outputSelectionStartLine(), 1);

			resetTestState();
		}

		void outputFindHonoursMatchCaseAndRegexpFlags()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("New new now"), true);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *down = findRadioButtonByText(*dialog, QStringLiteral("Down")))
					    down->setChecked(true);
				    if (auto *matchCase = findCheckBoxByText(*dialog, QStringLiteral("Match case")))
					    matchCase->setChecked(true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("new"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("new"));
			QCOMPARE(view.outputSelectionStartColumn(), 5);

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *down = findRadioButtonByText(*dialog, QStringLiteral("Down")))
					    down->setChecked(true);
				    if (auto *matchCase = findCheckBoxByText(*dialog, QStringLiteral("Match case")))
					    matchCase->setChecked(false);
				    if (auto *regexp = findCheckBoxByText(*dialog, QStringLiteral("Regular expression")))
					    regexp->setChecked(true);
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("n.w"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("New"));
			QCOMPARE(view.outputSelectionStartColumn(), 1);

			resetTestState();
		}

		void outputFindActivatesSplitAndAnchorsLivePaneAtBottom()
		{
			resetTestState();

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			for (int i = 0; i < 320; ++i)
			{
				if (i == 48)
					runtimeOutputForTest(view).appendOutputText(QStringLiteral("find_split_target_alpha"),
					                                            true);
				else
					runtimeOutputForTest(view).appendOutputText(QStringLiteral("find-split-fill-%1").arg(i),
					                                            true);
			}
			QCoreApplication::processEvents();
			QVERIFY(!view.isScrollbackSplitActive());

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("find_split_target_alpha"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("find_split_target_alpha"));
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar  = splitTop->verticalScrollBar();
			QScrollBar *liveBar = splitBottom->verticalScrollBar();
			QVERIFY(topBar);
			QVERIFY(liveBar);
			QTRY_VERIFY(topBar->value() < topBar->maximum());
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("find-split-live-tail"), true);
			QCoreApplication::processEvents();
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			resetTestState();
		}

		void outputFindAgainKeepsSplitResultInTopPaneAndLivePaneAnchored()
		{
			resetTestState();

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QCoreApplication::processEvents();

			for (int i = 0; i < 360; ++i)
			{
				if (i == 90 || i == 190)
					runtimeOutputForTest(view).appendOutputText(QStringLiteral("find_split_target_beta"),
					                                            true);
				else
					runtimeOutputForTest(view).appendOutputText(
					    QStringLiteral("find-next-split-fill-%1").arg(i), true);
			}
			QCoreApplication::processEvents();

			scheduleDialogInteraction(
			    [](const QDialog *dialog)
			    { return dialog->windowTitle() == QStringLiteral("Find in output buffer..."); },
			    [](const QDialog *dialog)
			    {
				    if (auto *combo = dialog->findChild<QComboBox *>())
					    combo->setCurrentText(QStringLiteral("find_split_target_beta"));
				    if (QPushButton *findButton = findButtonByText(*dialog, QStringLiteral("Find")))
					    QMetaObject::invokeMethod(findButton, "click", Qt::QueuedConnection);
			    });

			QVERIFY(view.doOutputFind(false));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("find_split_target_beta"));
			const int firstMatchLine = view.outputSelectionStartLine();
			QVERIFY(firstMatchLine > 0);
			QTRY_VERIFY(view.isScrollbackSplitActive());

			const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
			QVERIFY(splitTop);
			QVERIFY(splitBottom);
			QScrollBar *topBar  = splitTop->verticalScrollBar();
			QScrollBar *liveBar = splitBottom->verticalScrollBar();
			QVERIFY(topBar);
			QVERIFY(liveBar);
			QTRY_VERIFY(topBar->value() < topBar->maximum());
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			QVERIFY(view.doOutputFind(true));
			QCOMPARE(view.outputSelectionText(), QStringLiteral("find_split_target_beta"));
			const int nextMatchLine = view.outputSelectionStartLine();
			QVERIFY(nextMatchLine > 0);
			QVERIFY(nextMatchLine < firstMatchLine);
			QTRY_VERIFY(view.isScrollbackSplitActive());
			QTRY_VERIFY(topBar->value() < topBar->maximum());
			QTRY_COMPARE(liveBar->value(), liveBar->maximum());

			resetTestState();
		}

		void historyRecallWorksWhileOutputSelectionIsActive()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("north"));
			view.addToHistoryForced(QStringLiteral("south"));
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("selection-source"), true);
			QCoreApplication::processEvents();

			view.selectOutputLine(0);
			QVERIFY(view.hasOutputSelection());

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("south"));
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("north"));

			resetTestState();
		}

		void historyTraversalSaveDeletedCommandIsIndependentOfConfirmation_data()
		{
			QTest::addColumn<bool>("saveDeletedCommand");
			QTest::addColumn<bool>("confirmBeforeReplacingTyping");

			QTest::newRow("save-without-confirmation") << true << false;
			QTest::newRow("save-with-confirmation") << true << true;
			QTest::newRow("discard-without-confirmation") << false << false;
			QTest::newRow("discard-with-confirmation") << false << true;
		}

		void historyTraversalSaveDeletedCommandIsIndependentOfConfirmation()
		{
			QFETCH(bool, saveDeletedCommand);
			QFETCH(bool, confirmBeforeReplacingTyping);
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("arrow_keys_wrap"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));
			setTestWorldAttribute(QStringLiteral("save_deleted_command"),
			                      saveDeletedCommand ? QStringLiteral("1") : QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("confirm_before_replacing_typing"),
			                      confirmBeforeReplacingTyping ? QStringLiteral("1") : QStringLiteral("0"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("north"));
			view.addToHistoryForced(QStringLiteral("south"));

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			view.setInputText(QStringLiteral("unfinished command"), true);
			QCoreApplication::processEvents();

			const auto confirmationAcceptCount = std::make_shared<int>(0);
			if (confirmBeforeReplacingTyping)
			{
				scheduleDialogInteraction(
				    [](const QDialog *dialog)
				    {
					    const auto *messageBox = qobject_cast<const QMessageBox *>(dialog);
					    return messageBox &&
						       messageBox->text().contains(QStringLiteral("Replace your typing of"));
				    },
				    [confirmationAcceptCount](const QDialog *dialog)
				    {
					    if (auto *const messageBox =
						        qobject_cast<QMessageBox *>(const_cast<QDialog *>(dialog));
						    messageBox)
					    {
						    if (QAbstractButton *button = messageBox->button(QMessageBox::Ok))
						    {
							    ++*confirmationAcceptCount;
							    button->click();
						    }
					    }
				    });
			}

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(*confirmationAcceptCount, confirmBeforeReplacingTyping ? 1 : 0);
			QCOMPARE(view.inputText(), QStringLiteral("south"));

			QStringList expectedHistory{QStringLiteral("north"), QStringLiteral("south")};
			if (saveDeletedCommand)
				expectedHistory.push_back(QStringLiteral("unfinished command"));
			QCOMPARE(view.commandHistoryList(), expectedHistory);

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("north"));
			QTest::keyClick(input, Qt::Key_Down);
			QCOMPARE(view.inputText(), QStringLiteral("south"));
			QTest::keyClick(input, Qt::Key_Down);
			QCOMPARE(view.inputText(), saveDeletedCommand ? QStringLiteral("unfinished command") : QString());
			QCOMPARE(view.commandHistoryList(), expectedHistory);

			resetTestState();
		}

		void historyTraversalSavedDraftKeepsIndexAligned_data()
		{
			QTest::addColumn<int>("historyLimit");
			QTest::addColumn<QStringList>("initialHistory");
			QTest::addColumn<QStringList>("expectedHistory");

			QTest::newRow("evict-oldest-at-limit")
			    << 2 << QStringList{QStringLiteral("north"), QStringLiteral("south")}
			    << QStringList{QStringLiteral("south"), QStringLiteral("unfinished command")};
			QTest::newRow("deduplicate-older-draft")
			    << 3
			    << QStringList{QStringLiteral("unfinished command"), QStringLiteral("north"),
			                   QStringLiteral("south")}
			    << QStringList{QStringLiteral("north"), QStringLiteral("south"),
			                   QStringLiteral("unfinished command")};
		}

		void historyTraversalSavedDraftKeepsIndexAligned()
		{
			QFETCH(int, historyLimit);
			QFETCH(QStringList, initialHistory);
			QFETCH(QStringList, expectedHistory);
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("arrow_keys_wrap"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QString::number(historyLimit));
			setTestWorldAttribute(QStringLiteral("save_deleted_command"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("confirm_before_replacing_typing"), QStringLiteral("0"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			for (const QString &entry : initialHistory)
				view.addToHistoryForced(entry);

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			view.setInputText(QStringLiteral("unfinished command"), true);
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("south"));
			QCOMPARE(view.commandHistoryList(), expectedHistory);

			QTest::keyClick(input, Qt::Key_Down);
			QCOMPARE(view.inputText(), QStringLiteral("unfinished command"));
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("south"));
			QCOMPARE(view.commandHistoryList(), expectedHistory);

			resetTestState();
		}

		void partialHistoryTraversalSavedDraftKeepsIndexAlignedAfterDeduplication()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("arrow_recalls_partial"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("3"));
			setTestWorldAttribute(QStringLiteral("save_deleted_command"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("partial_save_character_threshold"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("confirm_before_replacing_typing"), QStringLiteral("0"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("hit"));
			view.addToHistoryForced(QStringLiteral("hit old"));
			view.addToHistoryForced(QStringLiteral("hit newest"));

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			view.setInputText(QStringLiteral("hit"), true);
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("hit newest"));
			QCOMPARE(view.commandHistoryList(),
			         QStringList(
			             {QStringLiteral("hit old"), QStringLiteral("hit newest"), QStringLiteral("hit")}));

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("hit old"));
			QTest::keyClick(input, Qt::Key_Down);
			QCOMPARE(view.inputText(), QStringLiteral("hit newest"));

			resetTestState();
		}

		void partialHistoryRecallSaveThreshold_data()
		{
			QTest::addColumn<bool>("partialRecall");
			QTest::addColumn<int>("threshold");
			QTest::addColumn<QString>("typedCommand");
			QTest::addColumn<QString>("historyCommand");
			QTest::addColumn<bool>("expectSaved");

			QTest::newRow("partial-below-threshold")
			    << true << 10 << QStringLiteral("sco") << QStringLiteral("score") << false;
			QTest::newRow("partial-at-threshold")
			    << true << 10 << QStringLiteral("abcdefghij") << QStringLiteral("abcdefghijk") << true;
			QTest::newRow("partial-zero-threshold")
			    << true << 0 << QStringLiteral("sco") << QStringLiteral("score") << true;
			QTest::newRow("full-recall-ignores-threshold")
			    << false << 10 << QStringLiteral("sco") << QStringLiteral("score") << true;
		}

		void partialHistoryRecallSaveThreshold()
		{
			QFETCH(bool, partialRecall);
			QFETCH(int, threshold);
			QFETCH(QString, typedCommand);
			QFETCH(QString, historyCommand);
			QFETCH(bool, expectSaved);
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("arrow_recalls_partial"),
			                      partialRecall ? QStringLiteral("1") : QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));
			setTestWorldAttribute(QStringLiteral("save_deleted_command"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("partial_save_character_threshold"),
			                      QString::number(threshold));
			setTestWorldAttribute(QStringLiteral("confirm_before_replacing_typing"), QStringLiteral("0"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(historyCommand);

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			view.setInputText(typedCommand, true);
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), historyCommand);
			QStringList expectedHistory{historyCommand};
			if (expectSaved)
				expectedHistory.push_back(typedCommand);
			QCOMPARE(view.commandHistoryList(), expectedHistory);

			resetTestState();
		}

		void arrowKeysNavigateInputCursorWhenHistoryTraversalDisabled()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("north"));
			view.addToHistoryForced(QStringLiteral("south"));
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			view.setInputText(QStringLiteral("line1\nline2"), true);

			QTextCursor cursor = input->textCursor();
			cursor.movePosition(QTextCursor::End);
			input->setTextCursor(cursor);
			QCoreApplication::processEvents();

			QCOMPARE(view.inputText(), QStringLiteral("line1\nline2"));
			QCOMPARE(input->textCursor().blockNumber(), 1);

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("line1\nline2"));
			QCOMPARE(input->textCursor().blockNumber(), 0);

			QTest::keyClick(input, Qt::Key_Down);
			QCOMPARE(view.inputText(), QStringLiteral("line1\nline2"));
			QCOMPARE(input->textCursor().blockNumber(), 1);

			resetTestState();
		}

		void partialHistoryRecallUsesPrefixAndNewestFirst()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("arrow_recalls_partial"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("hitman"));
			view.addToHistoryForced(QStringLiteral("hit man"));
			view.addToHistoryForced(QStringLiteral("hit123"));
			view.addToHistoryForced(QStringLiteral("hit 321"));
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			view.setInputText(QStringLiteral("hit"), true);
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hit 321"));

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hit123"));

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hit man"));

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hitman"));

			view.setInputText(QStringLiteral("hit "), true);
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hit 321"));

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hit man"));

			resetTestState();
		}

		void partialHistoryRecallReseedsAfterManualEdit()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("arrow_recalls_partial"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("hitman"));
			view.addToHistoryForced(QStringLiteral("hit man"));
			view.addToHistoryForced(QStringLiteral("hit123"));
			view.addToHistoryForced(QStringLiteral("hit 321"));
			QCoreApplication::processEvents();

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			view.setInputText(QStringLiteral("hit"), true);
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hit 321"));

			QTest::keyClick(input, Qt::Key_A, Qt::ControlModifier);
			QTest::keyClicks(input, QStringLiteral("hit "));
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hit 321"));

			QTest::keyClick(input, Qt::Key_Up, Qt::AltModifier);
			QCOMPARE(view.inputText(), QStringLiteral("hit man"));

			resetTestState();
		}

		void commandHistoryKeepsOnlyNewestDuplicateEntry()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();

			view.addToHistoryForced(QStringLiteral("look"));
			view.addToHistoryForced(QStringLiteral("north"));
			view.addToHistoryForced(QStringLiteral("look"));
			view.addToHistoryForced(QStringLiteral("south"));
			view.addToHistoryForced(QStringLiteral("look"));

			QCOMPARE(view.commandHistoryList(),
			         (QStringList{QStringLiteral("north"), QStringLiteral("south"), QStringLiteral("look")}));

			view.addToHistoryForced(QStringLiteral("look"));
			QCOMPARE(view.commandHistoryList(),
			         (QStringList{QStringLiteral("north"), QStringLiteral("south"), QStringLiteral("look")}));

			resetTestState();
		}

		void repeatLastCommandSendsHistoryTailAndPreservesInput()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			view.addToHistoryForced(QStringLiteral("qcmd-older-a14"));
			view.addToHistoryForced(QStringLiteral("qcmd-repeat-b92"));
			view.setInputText(QStringLiteral("qcmd-partial-c37"), true);
			QCoreApplication::processEvents();

			QSignalSpy sendSpy(&view, &WorldView::sendText);
			view.repeatLastCommand();

			QCOMPARE(sendSpy.size(), 1);
			QCOMPARE(sendSpy.constFirst().constFirst().toString(), QStringLiteral("qcmd-repeat-b92"));
			QCOMPARE(view.inputText(), QStringLiteral("qcmd-partial-c37"));
			QCOMPARE(view.commandHistoryList(),
			         (QStringList{QStringLiteral("qcmd-older-a14"), QStringLiteral("qcmd-repeat-b92")}));

			resetTestState();
		}

		void lineInformationTooltipShowsUnknownTimeWhenRuntimeLineHasNoTimestamp()
		{
			resetTestState();
			QToolTip::hideText();
			setTestWorldAttribute(QStringLiteral("line_information"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("tool_tip_start_time"), QStringLiteral("120000"));
			setTestWorldAttribute(QStringLiteral("tool_tip_visible_time"), QStringLiteral("5000"));

			runtimeForTest()->addLine(QStringLiteral("tooltip-source-line"), WorldRuntime::LineOutput, true,
			                          QDateTime{});

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint point = findLineInformationPoint(
			    *browser, [&view] { return view.m_pendingTooltipText.contains(QStringLiteral("Line 1, ")); });
			QVERIFY2(point.x() >= 0 && point.y() >= 0,
			         "Expected line-information tooltip probe point in rendered output.");
			QVERIFY(view.m_pendingTooltipText.contains(QStringLiteral("(unknown time)")));
			view.showScheduledHotspotTooltip();
			QVERIFY(view.m_activeTooltipText.contains(QStringLiteral("Line 1, ")));
			QVERIFY(view.m_activeTooltipText.contains(QStringLiteral("(unknown time)")));
			QCOMPARE(QToolTip::text(), view.m_activeTooltipText);
			QToolTip::hideText();

			resetTestState();
		}

		void lineInformationTooltipDisplaysTimestampInSystemLocalTime()
		{
			resetTestState();
			QToolTip::hideText();
			setTestWorldAttribute(QStringLiteral("line_information"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("tool_tip_start_time"), QStringLiteral("120000"));
			setTestWorldAttribute(QStringLiteral("tool_tip_visible_time"), QStringLiteral("5000"));

			constexpr qint64 epochMs   = 1772600767000;
			const QDateTime  localTime = QDateTime::fromMSecsSinceEpoch(epochMs).toLocalTime();
			const int        sourceOffsetSeconds =
			    localTime.offsetFromUtc() == 14 * 60 * 60 ? -12 * 60 * 60 : 14 * 60 * 60;
			const QDateTime sourceTime = QDateTime::fromMSecsSinceEpoch(
			    epochMs, QTimeZone::fromSecondsAheadOfUtc(sourceOffsetSeconds));
			QVERIFY(sourceTime.offsetFromUtc() != localTime.offsetFromUtc());

			WorldRuntime::LineEntry line;
			line.text       = QStringLiteral("tooltip-timestamp-line");
			line.flags      = WorldRuntime::LineOutput;
			line.hardReturn = true;
			line.time       = sourceTime;
			line.lineNumber = 1;
			runtimeForTest()->replaceOutputLines({line});

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint point = findLineInformationPoint(
			    *browser, [&view] { return view.m_pendingTooltipText.contains(QStringLiteral("Line 1, ")); });
			QVERIFY2(point.x() >= 0 && point.y() >= 0,
			         "Expected line-information tooltip probe point in rendered output.");
			const QString expected = localTime.toString(QStringLiteral("dddd, MMMM dd, HH:mm:ss"));
			const QString source   = sourceTime.toString(QStringLiteral("dddd, MMMM dd, HH:mm:ss"));
			QVERIFY(expected != source);
			QVERIFY(view.m_pendingTooltipText.contains(expected));
			QVERIFY(!view.m_pendingTooltipText.contains(source));
			QToolTip::hideText();

			resetTestState();
		}

		void lineInformationTooltipDoesNotShowOnBlankAreaOfRenderedLine()
		{
			resetTestState();
			QToolTip::hideText();
			setTestWorldAttribute(QStringLiteral("line_information"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("tool_tip_start_time"), QStringLiteral("120000"));
			setTestWorldAttribute(QStringLiteral("tool_tip_visible_time"), QStringLiteral("5000"));

			runtimeForTest()->addLine(QStringLiteral("tip"), WorldRuntime::LineOutput);

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint textPoint = findLineInformationPoint(
			    *browser, [&view] { return view.m_pendingTooltipText.contains(QStringLiteral("Line 1, ")); });
			QVERIFY2(textPoint.x() >= 0 && textPoint.y() >= 0,
			         "Expected line-information tooltip probe point in rendered output.");

			view.showScheduledHotspotTooltip();
			QVERIFY(view.m_activeTooltipText.contains(QStringLiteral("Line 1, ")));
			QCOMPARE(QToolTip::text(), view.m_activeTooltipText);

			const QRect  viewportRect = browser->viewport()->rect();
			const int    blankX = qBound(viewportRect.left(), viewportRect.right() - 2, viewportRect.right());
			const QPoint blankPoint(blankX, textPoint.y());
			QVERIFY(blankPoint.x() > textPoint.x());

			QTest::mouseMove(browser->viewport(), blankPoint);
			QCoreApplication::processEvents();
			QVERIFY(view.m_pendingTooltipText.isEmpty());
			QVERIFY(view.m_activeTooltipText.isEmpty());
			QToolTip::hideText();

			resetTestState();
		}

		void zeroTooltipStartTimeUsesDefaultDelay()
		{
			WorldRuntime runtime;
			runtime.applyDefaultWorldOptions();
			runtime.setWorldAttribute(QStringLiteral("tool_tip_start_time"), QStringLiteral("0"));
			WorldView view;
			view.setRuntime(&runtime);

			QCOMPARE(view.tooltipStartDelayMs(), 400);
		}

		void tooltipDurationUpdateOnlyReappliesOwningView()
		{
			QToolTip::hideText();
			WorldRuntime firstRuntime;
			WorldRuntime secondRuntime;
			firstRuntime.applyDefaultWorldOptions();
			secondRuntime.applyDefaultWorldOptions();

			WorldView firstView;
			WorldView secondView;
			firstView.setRuntime(&firstRuntime);
			secondView.setRuntime(&secondRuntime);
			firstView.scheduleHotspotTooltip(QStringLiteral("first"), QStringLiteral("first tooltip"),
			                                 QPoint(20, 20));
			firstView.showScheduledHotspotTooltip();
			secondView.scheduleHotspotTooltip(QStringLiteral("second"), QStringLiteral("second tooltip"),
			                                  QPoint(40, 40));
			secondView.showScheduledHotspotTooltip();
			QCOMPARE(QToolTip::text(), QStringLiteral("second tooltip"));

			firstView.applyTooltipVisibleTimeRuntimeSetting();
			QCOMPARE(QToolTip::text(), QStringLiteral("second tooltip"));
			QCOMPARE(secondView.m_activeTooltipGlobalPos, QPoint(40, 40));
			QToolTip::hideText();
		}

		void mxpRecommendOptionUsesRuntimeOptionApplication()
		{
			WorldRuntime runtime;
			runtime.applyDefaultWorldOptions();
			runtime.setWorldAttribute(QStringLiteral("mud_can_change_options"), QStringLiteral("1"));
			runtime.setWorldAttribute(QStringLiteral("mud_can_remove_underline"), QStringLiteral("1"));
			runtime.setWorldAttribute(QStringLiteral("use_mxp"), QString::number(eUseMXP));

			WorldView view;
			view.setRuntime(&runtime);
			QVERIFY(view.m_underlineHyperlinks);

			WorldRuntimeTestAccess::processRawDataPayload(
			    runtime, QByteArrayLiteral("\x1B[1z<RECOMMEND_OPTION underline_hyperlinks=0>"));

			QCOMPARE(runtime.worldAttributes().value(QStringLiteral("underline_hyperlinks")),
			         QStringLiteral("0"));
			QVERIFY(!view.m_underlineHyperlinks);
		}

		void runtimePartialOutputUsesNativeOverlayWithoutDocumentWrites()
		{
			resetTestState();

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->findChildren<QTextDocument *>().isEmpty());

			view.updatePartialOutputText(QStringLiteral("par"));
			QCoreApplication::processEvents();
			QStringList lines = view.outputLines();
			QCOMPARE(lines.size(), 1);
			QCOMPARE(lines.first(), QStringLiteral("par"));
			const WorldView::NativeOutputRenderLines &renderLines = view.nativeOutputRenderLines();
			QCOMPARE(renderLines.constFirst().firstRuntimeLineNumber, qint64{0});
			QCOMPARE(renderLines.constFirst().lastRuntimeLineNumber, qint64{0});
			const QVector<WorldView::NativeOutputSourceFragment> fragments =
			    view.nativeOutputSourceFragments(renderLines, 0);
			QCOMPARE(fragments.size(), 1);
			QCOMPARE(fragments.constFirst().kind, WorldView::NativeOutputSourceFragmentKind::PartialOutput);
			QCOMPARE(fragments.constFirst().partialRevision,
			         view.m_nativeRenderModel->m_nativePartialOutputRevision);
			QVERIFY(browser->findChildren<QTextDocument *>().isEmpty());

			view.updatePartialOutputText(QStringLiteral("part"));
			QCoreApplication::processEvents();
			lines = view.outputLines();
			QCOMPARE(lines.size(), 1);
			QCOMPARE(lines.first(), QStringLiteral("part"));
			QVERIFY(browser->findChildren<QTextDocument *>().isEmpty());

			view.clearPartialOutput();
			QCoreApplication::processEvents();
			QVERIFY(view.outputLines().isEmpty());
			QVERIFY(browser->findChildren<QTextDocument *>().isEmpty());

			WorldRuntime::StyleSpan partialSpan;
			partialSpan.length = 4;
			partialSpan.fore   = QColor(QStringLiteral("#123456"));
			partialSpan.back   = QColor(QStringLiteral("#654321"));
			partialSpan.bold   = true;
			view.updatePartialOutputText(QStringLiteral("temp"), {partialSpan});
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("final"), true);
			QCoreApplication::processEvents();
			lines = view.outputLines();
			QCOMPARE(lines, (QStringList{QStringLiteral("final"), QStringLiteral("temp")}));
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCache.constLast().spans.size(), 1);
			QCOMPARE(view.m_nativeRenderModel->m_nativeRenderLineCache.constLast().spans.constFirst(),
			         partialSpan);

			view.clearPartialOutput();
			QCoreApplication::processEvents();
			QCOMPARE(view.outputLines(), (QStringList{QStringLiteral("final")}));
			QVERIFY(browser->findChildren<QTextDocument *>().isEmpty());

			resetTestState();
		}

		void runtimePartialOutputEchoCommitFollowsPolicy_data()
		{
			QTest::addColumn<int>("actionSource");
			QTest::addColumn<bool>("optionEnabled");
			QTest::addColumn<bool>("echoCommitsPartial");

			QTest::newRow("user-default-off")
			    << static_cast<int>(WorldRuntime::eUserTyping) << false << false;
			QTest::newRow("user-typing-enabled")
			    << static_cast<int>(WorldRuntime::eUserTyping) << true << true;
			QTest::newRow("user-macro-enabled") << static_cast<int>(WorldRuntime::eUserMacro) << true << true;
			QTest::newRow("user-keypad-enabled")
			    << static_cast<int>(WorldRuntime::eUserKeypad) << true << true;
			QTest::newRow("user-accelerator-enabled")
			    << static_cast<int>(WorldRuntime::eUserAccelerator) << true << true;
			QTest::newRow("user-menu-enabled")
			    << static_cast<int>(WorldRuntime::eUserMenuAction) << true << true;
			QTest::newRow("trigger-enabled")
			    << static_cast<int>(WorldRuntime::eTriggerFired) << true << false;
			QTest::newRow("timer-enabled") << static_cast<int>(WorldRuntime::eTimerFired) << true << false;
			QTest::newRow("server-input-enabled")
			    << static_cast<int>(WorldRuntime::eInputFromServer) << true << false;
			QTest::newRow("world-action-enabled")
			    << static_cast<int>(WorldRuntime::eWorldAction) << true << false;
			QTest::newRow("script-enabled") << static_cast<int>(WorldRuntime::eLuaSandbox) << true << false;
			QTest::newRow("hotspot-enabled")
			    << static_cast<int>(WorldRuntime::eHotspotCallback) << true << false;
			QTest::newRow("dont-change-enabled")
			    << static_cast<int>(WorldRuntime::eDontChangeAction) << true << false;
			QTest::newRow("unknown-enabled")
			    << static_cast<int>(WorldRuntime::eUnknownActionSource) << true << false;
		}

		void runtimePartialOutputEchoCommitFollowsPolicy()
		{
			QFETCH(int, actionSource);
			QFETCH(bool, optionEnabled);
			QFETCH(bool, echoCommitsPartial);

			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("echo_force_terminates_partial_prompts"),
			                      optionEnabled ? QStringLiteral("1") : QStringLiteral("0"));

			WorldRuntime *const runtime = runtimeForTest();
			WorldView           view;
			setTestRuntime(view, runtime);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLinePartialReceived, &view,
			                 &WorldView::updatePartialOutputText);
			view.applyRuntimeSettings();

			const QString prompt = QStringLiteral("<1000aa 2000bb> ");
			runtime->receiveRawData(prompt.toUtf8());
			QTRY_COMPARE(view.outputLines().constLast(), prompt);

			runtime->setCurrentActionSource(static_cast<unsigned short>(actionSource));
			view.echoInputText(QStringLiteral("look\r\n"));

			QCOMPARE(view.commitPendingIncomingPartialOutput(), !echoCommitsPartial);
			resetTestState();
		}

		void runtimePartialOutputDoesNotCommitBeforeNote()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("echo_force_terminates_partial_prompts"),
			                      QStringLiteral("1"));
			WorldRuntime *const   runtime = runtimeForTest();
			WorldView             view;
			WorldCommandProcessor processor;
			setTestRuntime(view, runtime);
			processor.setRuntime(runtime);
			processor.setView(&view);
			QObject::connect(runtime, &WorldRuntime::incomingStyledLinePartialReceived, &view,
			                 &WorldView::updatePartialOutputText);
			view.applyRuntimeSettings();

			runtime->receiveRawData(QByteArrayLiteral("partial prompt> "));
			QTRY_COMPARE(view.outputLines().constLast(), QStringLiteral("partial prompt> "));
			processor.note(QStringLiteral("note"), true);

			QVERIFY(view.commitPendingIncomingPartialOutput());
			resetTestState();
		}

		void runtimeObserverAttachKeepsOutputDocumentEmpty()
		{
			resetTestState();

			WorldView view;
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->findChildren<QTextDocument *>().isEmpty());

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("pre-runtime-line"), true);
			QCoreApplication::processEvents();
			QVERIFY(view.outputLines().contains(QStringLiteral("pre-runtime-line")));
			QVERIFY(browser->findChildren<QTextDocument *>().isEmpty());

			runtimeForTest()->addLine(QStringLiteral("runtime-native-line"), WorldRuntime::LineOutput);

			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QTRY_COMPARE(view.outputLines().size(), 1);
			QCOMPARE(view.outputLines().first(), QStringLiteral("runtime-native-line"));
			QVERIFY(browser->findChildren<QTextDocument *>().isEmpty());

			resetTestState();
		}

		void linkedStyledRunsPreserveExactPlainText()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(720, 420);
			view.show();
			QCoreApplication::processEvents();

			const QString                    text = QStringLiteral("Visit help and report issues now");
			const QString                    href = QStringLiteral("https://example.org/osc8-layout");

			QVector<WorldRuntime::StyleSpan> spans;
			spans.reserve(sizeToInt(text.size()));
			for (qsizetype i = 0; i < text.size(); ++i)
			{
				WorldRuntime::StyleSpan span;
				span.length     = 1;
				span.actionType = WorldRuntime::ActionHyperlink;
				span.action     = href;
				span.bold       = (i % 2) == 0;
				span.fore       = (i % 3) == 0 ? QColor(QStringLiteral("#66ccff")) : QColor();
				spans.push_back(span);
			}

			runtimeOutputForTest(view).appendOutputTextStyled(text, spans, true);
			QCoreApplication::processEvents();

			const QStringList lines = view.outputLines();
			QVERIFY(!lines.isEmpty());
			QCOMPARE(lines.first(), text);

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint anchorPoint = findHyperlinkPoint(view, *browser, href);
			QVERIFY2(anchorPoint.x() >= 0 && anchorPoint.y() >= 0,
			         "Expected hyperlink anchor in rendered output.");

			resetTestState();
		}

		void hyperlinkHoverStatePersistsAndClearsDeterministically()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(720, 420);
			view.show();
			QCoreApplication::processEvents();

			WorldRuntime::StyleSpan linkSpan;
			linkSpan.length     = boundedSizeToInt(QStringLiteral("example-link").size());
			linkSpan.actionType = WorldRuntime::ActionHyperlink;
			linkSpan.action     = QStringLiteral("https://example.org/status-lock");

			runtimeOutputForTest(view).appendOutputTextStyled(QStringLiteral("example-link"), {linkSpan},
			                                                  true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);

			const QString href        = linkSpan.action;
			const QPoint  anchorPoint = findHyperlinkPoint(view, *browser, href);
			QVERIFY2(anchorPoint.x() >= 0 && anchorPoint.y() >= 0,
			         "Expected hyperlink anchor in rendered output.");
			auto sendMouseMove = [&view, browser](const QPoint &point)
			{
				const QPoint globalPoint = browser->viewport()->mapToGlobal(point);
				QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point), QPointF(globalPoint),
				                      Qt::NoButton, Qt::NoButton, Qt::NoModifier);
				static_cast<void>(view.eventFilter(browser->viewport(), &moveEvent));
				QCoreApplication::processEvents();
			};
			const QPoint resetPoint = findNonHyperlinkPoint(view, *browser);
			if (resetPoint.x() >= 0 && resetPoint.y() >= 0)
				sendMouseMove(resetPoint);

			QSignalSpy hoverSpy(&view, &WorldView::hyperlinkHighlighted);
			sendMouseMove(anchorPoint);
			QTRY_VERIFY(view.hyperlinkHoverActive());
			QTRY_VERIFY(!hoverSpy.isEmpty());
			QTRY_COMPARE(hoverSpy.back().at(0).toString(), href);

			// Additional movement over the same anchor must not clear hover state.
			sendMouseMove(anchorPoint + QPoint(1, 0));
			QVERIFY(view.hyperlinkHoverActive());

			// Moving to a non-anchor point must clear hover deterministically.
			const QPoint nonAnchorPoint = findNonHyperlinkPoint(view, *browser);
			QVERIFY2(nonAnchorPoint.x() >= 0 && nonAnchorPoint.y() >= 0,
			         "Expected non-anchor point in output viewport.");
			sendMouseMove(nonAnchorPoint);
			QTRY_VERIFY(!view.hyperlinkHoverActive());
			QTRY_VERIFY(!hoverSpy.isEmpty());
			QTRY_COMPARE(hoverSpy.back().at(0).toString(), QString());

			resetTestState();
		}

		void hyperlinkLeftClickEmitsHrefForCommandProcessorDispatch()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(720, 420);
			view.show();
			QCoreApplication::processEvents();

			WorldRuntime::StyleSpan span;
			span.length     = boundedSizeToInt(QStringLiteral("assistant").size());
			span.actionType = WorldRuntime::ActionSend;
			span.action     = QStringLiteral("examine assistant|consider assistant|attack assistant");
			span.hint       = QStringLiteral("Right mouse click to act|Examine assistant|Consider assistant|"
			                                 "Attack assistant");
			runtimeOutputForTest(view).appendOutputTextStyled(QStringLiteral("assistant"), {span}, true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint anchorPoint = findHyperlinkPoint(view, *browser, span.action);
			QVERIFY(anchorPoint.x() >= 0 && anchorPoint.y() >= 0);

			QSignalSpy activatedSpy(&view, &WorldView::hyperlinkActivated);
			QTest::mouseClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, anchorPoint);
			QVERIFY(view.m_hyperlinkActivationTimer->isActive());
			view.dispatchPendingHyperlinkActivation();
			QCOMPARE(activatedSpy.count(), 1);
			const QString emittedHref =
			    QUrl::fromPercentEncoding(activatedSpy.at(0).at(0).toString().toUtf8());
			QCOMPARE(emittedHref, span.action);

			resetTestState();
		}

		void nativeOutputRendererHyperlinkLeftClickEmitsHrefForCommandProcessorDispatch()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(720, 420);
			view.show();
			QCoreApplication::processEvents();

			WorldRuntime::StyleSpan span;
			span.length     = boundedSizeToInt(QStringLiteral("assistant").size());
			span.actionType = WorldRuntime::ActionSend;
			span.action     = QStringLiteral("examine assistant|consider assistant|attack assistant");
			span.hint       = QStringLiteral("Right mouse click to act|Examine assistant|Consider assistant|"
			                                 "Attack assistant");
			runtimeOutputForTest(view).appendOutputTextStyled(QStringLiteral("assistant"), {span}, true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint anchorPoint = findHyperlinkPoint(view, *browser, span.action);
			QVERIFY(anchorPoint.x() >= 0 && anchorPoint.y() >= 0);

			QSignalSpy activatedSpy(&view, &WorldView::hyperlinkActivated);
			QTest::mouseClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, anchorPoint);
			QVERIFY(view.m_hyperlinkActivationTimer->isActive());
			view.dispatchPendingHyperlinkActivation();
			QCOMPARE(activatedSpy.count(), 1);
			const QString emittedHref =
			    QUrl::fromPercentEncoding(activatedSpy.at(0).at(0).toString().toUtf8());
			QCOMPARE(emittedHref, span.action);
			resetTestState();
		}

		void rightClickOnLinkPrefersSelectionMenuAndCopiesHtml() const
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(720, 420);
			view.show();
			QCoreApplication::processEvents();

			WorldRuntime::StyleSpan span;
			span.length     = boundedSizeToInt(QStringLiteral("assistant").size());
			span.actionType = WorldRuntime::ActionSend;
			span.action     = QStringLiteral("examine assistant|consider assistant|attack assistant");
			span.hint       = QStringLiteral("Right mouse click to act|Examine assistant|Consider assistant|"
			                                 "Attack assistant");
			span.fore       = QColor(QStringLiteral("#123456"));
			span.back       = QColor(QStringLiteral("#654321"));
			runtimeOutputForTest(view).appendOutputTextStyled(QStringLiteral("assistant"), {span}, true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint anchorPoint = findHyperlinkPoint(view, *browser, span.action);
			QVERIFY(anchorPoint.x() >= 0 && anchorPoint.y() >= 0);
			const QPoint globalAnchorPos = browser->viewport()->mapToGlobal(anchorPoint);

			struct MenuCaptureFilter final : QObject
			{
					explicit MenuCaptureFilter(QStringList *capturedActions, bool *captured,
					                           QString actionToTrigger = {}, bool *actionTriggered = nullptr)
					    : m_capturedActions(capturedActions), m_captured(captured),
					      m_actionToTrigger(std::move(actionToTrigger)), m_actionTriggered(actionTriggered)
					{
					}

					bool eventFilter(QObject *watched, QEvent *event) override
					{
						if (!m_capturedActions || !m_captured || *m_captured || event->type() != QEvent::Show)
							return QObject::eventFilter(watched, event);
						auto *menu = qobject_cast<QMenu *>(watched);
						if (!menu)
							return QObject::eventFilter(watched, event);

						const QList<QAction *> actions = menu->actions();
						m_capturedActions->reserve(actions.size());
						QAction *requestedAction = nullptr;
						for (QAction *action : actions)
						{
							if (action)
							{
								m_capturedActions->push_back(action->text());
								if (action->text() == m_actionToTrigger)
									requestedAction = action;
							}
						}
						*m_captured = true;
						QPointer<QAction> actionGuard(requestedAction);
						QPointer<QMenu>   menuGuard(menu);
						QMetaObject::invokeMethod(
						    menu,
						    [actionGuard, menuGuard, actionTriggered = m_actionTriggered]
						    {
							    if (actionGuard)
							    {
								    actionGuard->trigger();
								    if (actionTriggered)
									    *actionTriggered = true;
							    }
							    if (menuGuard)
								    menuGuard->close();
						    },
						    Qt::QueuedConnection);
						return QObject::eventFilter(watched, event);
					}

				private:
					QStringList *m_capturedActions{nullptr};
					bool        *m_captured{nullptr};
					QString      m_actionToTrigger;
					bool        *m_actionTriggered{nullptr};
			};

			auto captureWorldMenuActions = [&view](const QPoint  &globalPos,
			                                       const QString &actionToTrigger = {},
			                                       bool          *actionTriggered = nullptr) -> QStringList
			{
				QStringList       capturedActions;
				bool              captured = false;
				MenuCaptureFilter filter(&capturedActions, &captured, actionToTrigger, actionTriggered);
				qApp->installEventFilter(&filter);
				const bool shown = view.showWorldContextMenuAtGlobalPos(globalPos);
				qApp->removeEventFilter(&filter);
				if (!shown || !captured)
					return {};
				return capturedActions;
			};

			const QStringList linkMenuActions = captureWorldMenuActions(globalAnchorPos);
			QCOMPARE(linkMenuActions,
			         (QStringList{QStringLiteral("Examine assistant"), QStringLiteral("Consider assistant"),
			                      QStringLiteral("Attack assistant")}));

			view.selectOutputRange(0, 0, 3);
			QTRY_VERIFY(view.hasOutputSelection());
			bool              copyAsHtmlTriggered  = false;
			const QStringList selectionMenuActions = captureWorldMenuActions(
			    globalAnchorPos, QStringLiteral("Copy as HTML"), &copyAsHtmlTriggered);
			QCOMPARE(selectionMenuActions,
			         (QStringList{QStringLiteral("Copy"), QStringLiteral("Copy as HTML")}));
			QVERIFY(copyAsHtmlTriggered);

			const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
			QVERIFY(mime);
			QVERIFY(mime->hasHtml());
			QCOMPARE(mime->text(), mime->html());
			QVERIFY(mime->html().contains(QStringLiteral("ass")));
			QVERIFY(mime->html().contains(QStringLiteral("color:#123456")));
			QVERIFY(mime->html().contains(QStringLiteral("background-color:#654321")));

			resetTestState();
		}

		void nativeOutputRendererOverlayMiniWindowRendersAboveOutputCanvas()
		{
			resetTestState();

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			const QRect stackRect = outputStack->rect();
			const int   width     = qMin(120, qMax(24, stackRect.width() / 4));
			const int   height    = qMin(60, qMax(20, stackRect.height() / 6));
			const QRect overlayRect(10, 10, width, height);
			QVERIFY(stackRect.contains(overlayRect.adjusted(0, 0, -1, -1)));

			appendTestMiniWindow(QStringLiteral("native-overlay"), overlayRect, 0, QColor(255, 0, 0));
			nativeCanvas->update();
			outputStack->update();
			QCoreApplication::processEvents();

			const QPixmap grabbed = view.grab();
			QVERIFY(!grabbed.isNull());
			const QImage image       = grabbed.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
			const qreal  dpr         = grabbed.devicePixelRatio();
			QPoint       samplePoint = outputStack->mapTo(&view, overlayRect.center());
			samplePoint.setX(qBound(0, qRound(samplePoint.x() * dpr), image.width() - 1));
			samplePoint.setY(qBound(0, qRound(samplePoint.y() * dpr), image.height() - 1));
			const QColor sampled = image.pixelColor(samplePoint);
			QVERIFY(sampled.red() > 200);
			QVERIFY(sampled.green() < 80);
			QVERIFY(sampled.blue() < 80);
			resetTestState();
		}

		/** @brief Supplies surface composition and head-trimming cases for actual widget scrolling. */
		/** @brief Keeps scroll input correct when completed output has not reached a widget paint. */
		void nativeOutputCompositionScrollsBeforeQueuedPaint()
		{
			resetTestState();
			const ScopedTestStateReset resetState;
			setTestWorldAttribute(QStringLiteral("auto_pause"), QStringLiteral("1"));
			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QWidget *const canvas = findNativeOutputCanvas(view);
			QVERIFY(canvas);
			canvas->repaint();
			PaintEventCounter paints;
			canvas->installEventFilter(&paints);
			for (int line = 0; line < 220; ++line)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("queued-scroll-%1").arg(line),
				                                            true);

			bool scrolled = false;
			QMetaObject::invokeMethod(
			    &view,
			    [&]
			    {
				    QCOMPARE(paints.count(), 0);
				    QTextBrowser *const browser = findVisibleOutputBrowser(view);
				    QVERIFY(browser);
				    const QPointF local(browser->viewport()->rect().center());
				    const QPointF global(browser->viewport()->mapToGlobal(local.toPoint()));
				    QWheelEvent   wheel(local, global, QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
					                    Qt::NoScrollPhase, false);
				    QCoreApplication::sendEvent(browser->viewport(), &wheel);
				    QVERIFY(view.isScrollbackSplitActive());
				    QVERIFY(view.m_nativePrimaryScrollState.maximum > 0);
				    QCOMPARE(paints.count(), 0);
				    scrolled = true;
			    },
			    Qt::QueuedConnection);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QVERIFY(scrolled);
		}

		/** @brief Covers opaque, keyed, translucent, tiled, overlapping, and capped output surfaces. */
		void nativeOutputCompositionScrollsOnlyVisibleDamage_data()
		{
			QTest::addColumn<int>("surface");
			QTest::addColumn<bool>("capped");
			QTest::addColumn<int>("chunkSize");
			for (int surface = 0; surface <= 11; ++surface)
				for (bool capped : {false, true})
					for (int chunkSize : {1, 4})
						QTest::newRow(qPrintable(QStringLiteral("surface-%1-%2-chunk-%3")
						                             .arg(surface)
						                             .arg(capped ? "capped" : "growing")
						                             .arg(chunkSize)))
						    << surface << capped << chunkSize;
		}

		/** @brief Compares actual incremental backing pixels with complete native composition. */
		void nativeOutputCompositionScrollsOnlyVisibleDamage()
		{
			QFETCH(int, surface);
			QFETCH(bool, capped);
			QFETCH(int, chunkSize);
			const QString home =
			    QDir(QCoreApplication::applicationDirPath())
			        .filePath(QStringLiteral("native-composition-%1-%2").arg(surface).arg(capped));
			QVERIFY(QDir().mkpath(home));
			WorldRuntime runtime;
			runtime.setStartupDirectory(home);
			runtime.setWorldAttribute(QStringLiteral("max_output_lines"),
			                          capped ? QStringLiteral("80") : QStringLiteral("5000"));
			WorldCommandProcessor processor;
			WorldView             view;
			processor.setRuntime(&runtime);
			processor.setView(&view);
			runtime.setCommandProcessor(&processor);
			view.setRuntime(&runtime);
			QObject::connect(&runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			QObject::connect(&runtime, &WorldRuntime::miniWindowsChanged, &view,
			                 &WorldView::onMiniWindowsChanged);
			view.resize(900, 500);
			view.show();
			runtime.beginOutputViewMutationBatch();
			for (int i = 0; i < 80; ++i)
				runtime.addLine(QStringLiteral("line %1 ").arg(i) +
				                    QStringLiteral("abcdefghijklmnopqrstuvwxyz 0123456789 ").repeated(5),
				                WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();

			if (surface == 1 || surface == 2 || surface == 3 || surface == 9 || surface == 10)
			{
				const bool keyed = surface == 2 || surface == 9 || surface == 10;
				const bool tiled = surface == 10;
				const int  flags = (tiled ? 0 : kMiniWindowAbsoluteLocation) |
				                   (keyed ? kMiniWindowTransparent : 0) |
				                   (surface == 3 ? kMiniWindowDrawUnderneath : 0);
				QCOMPARE(runtime.windowCreate(QStringLiteral("stationary"), 180, 65, tiled ? 64 : 330,
				                              tiled ? 48 : 260, tiled ? 13 : 0, flags,
				                              keyed ? QColor(Qt::magenta) : QColor(20, 120, 60), {}),
				         eOK);
				QCOMPARE(runtime.windowShow(QStringLiteral("stationary"), true), eOK);
				if (keyed)
					QCOMPARE(runtime.windowRectOp(QStringLiteral("stationary"), 2, 10, 10, tiled ? 26 : 100,
					                              tiled ? 26 : 150, 0x0000ff00, 0),
					         eOK);
				if (surface == 9)
				{
					QCOMPARE(runtime.windowCreate(QStringLiteral("above"), 210, 85, 180, 180, 0,
					                              kMiniWindowAbsoluteLocation, QColor(Qt::blue), {}),
					         eOK);
					QCOMPARE(runtime.windowShow(QStringLiteral("above"), true), eOK);
				}
			}
			if ((surface >= 4 && surface <= 8) || surface == 11)
			{
				const bool alpha = surface >= 5;
				QImage     image(140, 100,
				                 surface == 11
				                     ? QImage::Format_RGBA64_Premultiplied
									 : (alpha ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32));
				image.fill(QColor(0, 200, 40, surface == 6 ? 0 : (surface == 5 || surface == 8 ? 128 : 255)));
				if (surface == 11)
					image.fill(QColor::fromRgba64(QRgba64::fromRgba64(0, 50000, 5000, 65534)));
				QVERIFY(image.save(QDir(home).filePath(QStringLiteral("foreground.png"))));
				QCOMPARE(runtime.setForegroundImage(QStringLiteral("foreground.png"), surface >= 7 ? 13 : 12),
				         eOK);
			}
			view.refreshMiniWindows(true);
			if (surface == 11)
				QVERIFY(view.m_nativeForegroundImageCoverage.sourceOpaque.isEmpty());
			QWidget *const canvas = view.m_nativeOutputCanvas;
			QVERIFY(canvas);
			QTRY_VERIFY(!nativeOutputBackingImage(canvas).isNull());
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			const int initialScroll = view.outputScrollPosition();
			QVERIFY(initialScroll > 0);
			PaintEventCounter paints;
			canvas->installEventFilter(&paints);
			for (int step = 0; step < 4; ++step)
			{
				paints.reset();
				runtime.receiveRawData(
				    QByteArrayLiteral("incoming one abcdefghijklmnopqrstuvwxyz 0123456789\r\n")
				        .repeated(chunkSize));
				QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
				runtime.receiveRawData(
				    QByteArrayLiteral("incoming two abcdefghijklmnopqrstuvwxyz 0123456789\r\n")
				        .repeated(chunkSize));
				QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
				QCoreApplication::processEvents();
				QCoreApplication::processEvents();
				QTRY_VERIFY(!view.m_nativeRuntimeOutputPresentationQueued &&
				            !view.m_nativeOutputRepaintQueued && !view.m_nativeOutputScrollBlitPending);
				const QImage incremental = nativeOutputBackingImage(canvas);
				QVERIFY(!incremental.isNull());
				QCOMPARE(runtime.lines().size(), capped ? 80 : 80 + 2 * chunkSize * (step + 1));
				if (surface == 7)
					QCOMPARE(paints.count(), 0);
				if (surface == 0 || surface == 1 || surface == 2 || surface == 4 || surface == 6)
				{
					QCOMPARE(paints.count(), 1);
					// Qt can copy backing pixels only when each submitted scroll is device-pixel aligned.
					const qreal deviceShift =
					    chunkSize * view.outputScrollUnitsPerLine() * canvas->devicePixelRatioF();
					if (qFuzzyCompare(deviceShift, std::round(deviceShift)))
						QVERIFY(!QRegion(view.nativeOutputPaneRect(view.m_output))
						             .subtracted(paints.region())
						             .isEmpty());
				}
				canvas->update();
				QCoreApplication::sendPostedEvents(canvas->window(), QEvent::UpdateRequest);
				QCoreApplication::processEvents();
				QCOMPARE(incremental, nativeOutputBackingImage(canvas));
			}
			if (capped)
				QCOMPARE(view.outputScrollPosition(), initialScroll);
			else
				QVERIFY(view.outputScrollPosition() > initialScroll);
			canvas->removeEventFilter(&paints);
			processor.setView(nullptr);
			processor.setRuntime(nullptr);
			runtime.setCommandProcessor(nullptr);
			view.setRuntime(nullptr);
		}

		/** @brief Covers ordinary and drag capture with opaque/keyed surfaces and changes of layer. */
		void nativeOutputCompositionCaptureBoundsDamage_data()
		{
			QTest::addColumn<bool>("drag");
			QTest::addColumn<bool>("keyed");
			QTest::addColumn<bool>("underneath");
			for (bool drag : {false, true})
				for (bool keyed : {false, true})
					for (bool underneath : {false, true})
						QTest::newRow(qPrintable(
						    QStringLiteral("drag-%1-keyed-%2-under-%3").arg(drag).arg(keyed).arg(underneath)))
						    << drag << keyed << underneath;
		}

		/** @brief Keeps capture pixel updates within the changed miniwindow and preserves displayed pixels. */
		void nativeOutputCompositionCaptureBoundsDamage()
		{
			QFETCH(bool, drag);
			QFETCH(bool, keyed);
			QFETCH(bool, underneath);
			WorldRuntime runtime;
			WorldView    view;
			view.setRuntime(&runtime);
			const auto detach = qScopeGuard([&] { view.setRuntime(nullptr); });
			QObject::connect(&runtime, &WorldRuntime::miniWindowsChanged, &view,
			                 &WorldView::onMiniWindowsChanged);
			view.resize(760, 460);
			constexpr QRect changedRect(40, 40, 80, 40);
			constexpr QRect unchangedRect(280, 180, 100, 70);
			const QString   name  = QStringLiteral("changed");
			const int       flags = kMiniWindowAbsoluteLocation | (keyed ? kMiniWindowTransparent : 0) |
			                        (underneath ? kMiniWindowDrawUnderneath : 0);
			QCOMPARE(runtime.windowCreate(name, changedRect.x(), changedRect.y(), changedRect.width(),
			                              changedRect.height(), 0, flags & ~kMiniWindowDrawUnderneath,
			                              keyed ? QColor(Qt::magenta) : QColor(Qt::red), {}),
			         eOK);
			if (keyed)
				QCOMPARE(runtime.windowRectOp(name, 2, 8, 8, 72, 32, 0x0000ff00, 0), eOK);
			QCOMPARE(runtime.windowShow(name, true), eOK);
			QCOMPARE(runtime.windowAddHotspot(name, QStringLiteral("hold"), 0, 0, 80, 40, {}, {}, {}, {}, {},
			                                  {}, 0, 0, {}),
			         eOK);
			if (drag)
				QCOMPARE(runtime.windowDragHandler(name, QStringLiteral("hold"),
				                                   QStringLiteral("capture_move"), {}, 0, {}),
				         eOK);
			QCOMPARE(runtime.windowCreate(QStringLiteral("unchanged"), unchangedRect.x(), unchangedRect.y(),
			                              unchangedRect.width(), unchangedRect.height(), 0,
			                              kMiniWindowAbsoluteLocation, QColor(Qt::blue), {}),
			         eOK);
			QCOMPARE(runtime.windowShow(QStringLiteral("unchanged"), true), eOK);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QWidget *const canvas = view.m_nativeOutputCanvas;
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			canvas->repaint();
			PaintEventCounter paints;
			canvas->installEventFilter(&paints);
			const QPoint  point = changedRect.center();
			const QPointF global(view.m_outputStack->mapToGlobal(point));
			QMouseEvent   press(QEvent::MouseButtonPress, QPointF(point), global, Qt::LeftButton,
			                    Qt::LeftButton, Qt::NoModifier);
			QVERIFY(view.handleMiniWindowMousePress(&press, false, view.m_outputStack));
			QVERIFY(view.isMiniWindowCaptureActive());
			QCOMPARE(view.isMiniWindowDragCaptureActive(), drag);
			if (underneath)
				QCOMPARE(runtime.windowPosition(name, changedRect.x(), changedRect.y(), 0, flags), eOK);
			QCOMPARE(runtime.windowSetPixel(name, 12, 12, 0x00ff0000), eOK);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCOMPARE(paints.count(), 0);
			const QRegion allowed(changedRect.adjusted(-1, -1, 1, 1));
			const QRegion pending = view.m_pendingMiniWindowOverlayDirtyRegion.united(
			    view.m_pendingMiniWindowUnderlayDirtyRegion);
			QVERIFY(!pending.isEmpty());
			QVERIFY(pending.subtracted(allowed).isEmpty());
			if (!keyed)
				QCOMPARE(pending, allowed);
			QCoreApplication::sendPostedEvents(canvas->window(), QEvent::UpdateRequest);
			QTRY_VERIFY(paints.count() > 0);
			QVERIFY(paints.region().subtracted(QRegion(changedRect.adjusted(-2, -2, 2, 2))).isEmpty());
			QVERIFY(!paints.region().intersects(unchangedRect));
			const QImage incremental = nativeOutputBackingImage(canvas);
			QVERIFY(!incremental.isNull());
			canvas->repaint();
			QCOMPARE(incremental, nativeOutputBackingImage(canvas));
			QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), global, Qt::LeftButton,
			                    Qt::NoButton, Qt::NoModifier);
			QVERIFY(view.handleMiniWindowMouseRelease(&release, view.m_outputStack));
			QVERIFY(!view.isMiniWindowCaptureActive());
		}

		/** @brief Covers captured geometry accumulation with keyed surfaces, both layers, and head trimming. */
		void nativeOutputCompositionCapturedMovesAndScroll_data()
		{
			QTest::addColumn<bool>("keyed");
			QTest::addColumn<bool>("underneath");
			QTest::addColumn<bool>("capped");
			for (bool keyed : {false, true})
				for (bool underneath : {false, true})
					for (bool capped : {false, true})
						QTest::newRow(qPrintable(QStringLiteral("keyed-%1-under-%2-capped-%3")
						                             .arg(keyed)
						                             .arg(underneath)
						                             .arg(capped)))
						    << keyed << underneath << capped;
		}

		/** @brief Preserves unpainted captured moves, resizing, and scaling across incoming scroll copies. */
		void nativeOutputCompositionCapturedMovesAndScroll()
		{
			QFETCH(bool, keyed);
			QFETCH(bool, underneath);
			QFETCH(bool, capped);
			WorldRuntime          runtime;
			WorldCommandProcessor processor;
			WorldView             view;
			runtime.setWorldAttribute(QStringLiteral("max_output_lines"),
			                          capped ? QStringLiteral("80") : QStringLiteral("5000"));
			processor.setRuntime(&runtime);
			processor.setView(&view);
			runtime.setCommandProcessor(&processor);
			view.setRuntime(&runtime);
			const auto detach = qScopeGuard(
			    [&]
			    {
				    view.setRuntime(nullptr);
				    runtime.setCommandProcessor(nullptr);
				    processor.setView(nullptr);
				    processor.setRuntime(nullptr);
			    });
			QObject::connect(&runtime, &WorldRuntime::incomingStyledLineReceived, &processor,
			                 &WorldCommandProcessor::onIncomingStyledLineReceived);
			QObject::connect(&runtime, &WorldRuntime::miniWindowsChanged, &view,
			                 &WorldView::onMiniWindowsChanged);
			view.resize(900, 500);
			runtime.beginOutputViewMutationBatch();
			for (int line = 0; line < 80; ++line)
				runtime.addLine(
				    QStringLiteral("capture line %1 abcdefghijklmnopqrstuvwxyz 0123456789").arg(line),
				    WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			const QString name       = QStringLiteral("moving");
			const QColor  background = keyed ? QColor(Qt::magenta) : QColor(Qt::red);
			const int layerFlags = kMiniWindowAbsoluteLocation | (underneath ? kMiniWindowDrawUnderneath : 0);
			const int flags      = layerFlags | (keyed ? kMiniWindowTransparent : 0);
			QCOMPARE(runtime.windowCreate(name, 40, 40, 80, 40, 0, flags & ~kMiniWindowDrawUnderneath,
			                              background, {}),
			         eOK);
			if (keyed)
				QCOMPARE(runtime.windowRectOp(name, 2, 8, 8, 72, 32, 0x0000ff00, 0), eOK);
			QCOMPARE(runtime.windowShow(name, true), eOK);
			QCOMPARE(runtime.windowAddHotspot(name, QStringLiteral("drag"), 0, 0, 80, 40, {}, {}, {}, {}, {},
			                                  {}, 0, 0, {}),
			         eOK);
			QCOMPARE(runtime.windowDragHandler(name, QStringLiteral("drag"), QStringLiteral("capture_move"),
			                                   {}, 0, {}),
			         eOK);
			QCOMPARE(runtime.windowCreate(QStringLiteral("peer"), 300, 150, 50, 32, 0, layerFlags,
			                              QColor(Qt::blue), {}),
			         eOK);
			QCOMPARE(runtime.windowShow(QStringLiteral("peer"), true), eOK);
			view.show();
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QWidget *const canvas = view.m_nativeOutputCanvas;
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			canvas->repaint();
			QVERIFY(view.m_nativePrimaryPaintState.valid);
			const QRect      initialPeer = runtime.miniWindow(QStringLiteral("peer"))->rect;
			constexpr QPoint point(80, 60);
			QMouseEvent press(QEvent::MouseButtonPress, QPointF(point),
			                  QPointF(view.m_outputStack->mapToGlobal(point)), Qt::LeftButton, Qt::LeftButton,
			                  Qt::NoModifier);
			QVERIFY(view.handleMiniWindowMousePress(&press, false, view.m_outputStack));
			QVERIFY(view.isMiniWindowDragCaptureActive());
			if (underneath)
				QCOMPARE(runtime.windowPosition(name, 40, 40, 0, flags), eOK);
			PaintEventCounter paints;
			canvas->installEventFilter(&paints);
			QRegion                    positions(runtime.miniWindow(name)->rect);
			bool                       copied = false;
			const std::array<QRect, 3> changes{QRect(160, 90, 100, 56), QRect(700, 400, 230, 140),
			                                   QRect(240, 180, 110, 64)};
			for (int index = 0; index < static_cast<int>(changes.size()); ++index)
			{
				const QRect change = changes.at(index);
				QCOMPARE(runtime.windowResize(name, change.width(), change.height(),
				                              MiniWindowUtils::colorToRef(background)),
				         eOK);
				QCOMPARE(runtime.windowPosition(name, change.x(), change.y(), 0, flags), eOK);
				QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
				positions += runtime.miniWindow(name)->rect;
				const QRegion pending = view.m_pendingMiniWindowOverlayDirtyRegion.united(
				    view.m_pendingMiniWindowUnderlayDirtyRegion);
				QVERIFY(!pending.contains(QPoint(5, 5)));
				if (index < 2)
				{
					runtime.receiveRawData(
					    QByteArrayLiteral("capture incoming abcdefghijklmnopqrstuvwxyz\r\n").repeated(4));
					QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
					copied |= view.m_nativeOutputScrollBlitPending;
				}
			}
			QCOMPARE(paints.count(), 0);
			QVERIFY(copied);
			QVERIFY(runtime.miniWindow(QStringLiteral("peer"))->rect != initialPeer);
			const QRegion pending = view.m_pendingMiniWindowOverlayDirtyRegion.united(
			    view.m_pendingMiniWindowUnderlayDirtyRegion);
			QVERIFY(positions.subtracted(pending).isEmpty() || keyed);
			QCoreApplication::sendPostedEvents(canvas->window(), QEvent::UpdateRequest);
			QTRY_VERIFY(paints.count() > 0);
			QTRY_VERIFY(!view.m_nativeOutputScrollBlitPending &&
			            view.m_pendingMiniWindowOverlayDirtyRegion.isEmpty() &&
			            view.m_pendingMiniWindowUnderlayDirtyRegion.isEmpty());
			QCOMPARE(runtime.lines().size(), capped ? 80 : 88);
			const QImage incremental = nativeOutputBackingImage(canvas);
			QVERIFY(!incremental.isNull());
			canvas->repaint();
			QCOMPARE(incremental, nativeOutputBackingImage(canvas));
			const QPoint releasePoint = runtime.miniWindow(name)->rect.center();
			QMouseEvent  release(QEvent::MouseButtonRelease, QPointF(releasePoint),
			                     QPointF(view.m_outputStack->mapToGlobal(releasePoint)), Qt::LeftButton,
			                     Qt::NoButton, Qt::NoModifier);
			QVERIFY(view.handleMiniWindowMouseRelease(&release, view.m_outputStack));
			QVERIFY(!view.isMiniWindowCaptureActive());
			QCOMPARE(runtime.miniWindow(QStringLiteral("peer"))->rect, initialPeer);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCoreApplication::sendPostedEvents(canvas->window(), QEvent::UpdateRequest);
			QTRY_VERIFY(view.m_pendingMiniWindowOverlayDirtyRegion.isEmpty() &&
			            view.m_pendingMiniWindowUnderlayDirtyRegion.isEmpty());
			const QImage released = nativeOutputBackingImage(canvas);
			canvas->repaint();
			QCOMPARE(released, nativeOutputBackingImage(canvas));
		}

		/** @brief Verifies queued surface changes and view transitions reconstruct all affected pixels. */
		void nativeOutputCompositionRetainsDamageAcrossSurfaceLifecycle()
		{
			WorldRuntime runtime;
			WorldView    view;
			view.setRuntime(&runtime);
			QObject::connect(&runtime, &WorldRuntime::miniWindowsChanged, &view,
			                 &WorldView::onMiniWindowsChanged);
			view.resize(900, 500);
			view.show();
			runtime.beginOutputViewMutationBatch();
			for (int i = 0; i < 80; ++i)
				runtime.addLine(QStringLiteral("line %1 ").arg(i) +
				                    QStringLiteral("abcdefghijklmnopqrstuvwxyz ").repeated(6),
				                WorldRuntime::LineOutput, true);
			runtime.endOutputViewMutationBatch();
			constexpr int flags = kMiniWindowAbsoluteLocation | kMiniWindowTransparent;
			QCOMPARE(runtime.windowCreate(QStringLiteral("moving"), 180, 65, 330, 260, 0, flags,
			                              QColor(Qt::magenta), {}),
			         eOK);
			QCOMPARE(runtime.windowRectOp(QStringLiteral("moving"), 2, 10, 10, 100, 150, 0x0000ff00, 0), eOK);
			QCOMPARE(runtime.windowShow(QStringLiteral("moving"), true), eOK);
			view.refreshMiniWindows(true);
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QWidget *const canvas = view.m_nativeOutputCanvas;
			QVERIFY(!nativeOutputBackingImage(canvas).isNull());
			for (int step = 0; step < 8; ++step)
			{
				switch (step)
				{
				case 0:
					QCOMPARE(runtime.windowSetPixel(QStringLiteral("moving"), 5, 5, 0x0000ff00), eOK);
					break;
				case 1:
					QCOMPARE(runtime.windowPosition(QStringLiteral("moving"), 420, 130, 0, flags), eOK);
					break;
				case 2:
					QCOMPARE(runtime.windowShow(QStringLiteral("moving"), false), eOK);
					break;
				case 3:
					QCOMPARE(runtime.windowShow(QStringLiteral("moving"), true), eOK);
					break;
				case 4:
					QCOMPARE(runtime.windowDelete(QStringLiteral("moving")), eOK);
					break;
				case 5:
					QCOMPARE(runtime.windowCreate(QStringLiteral("moving"), 90, 110, 330, 260, 0, flags,
					                              QColor(Qt::blue), {}),
					         eOK);
					QCOMPARE(runtime.windowShow(QStringLiteral("moving"), true), eOK);
					break;
				case 6:
					view.setOutputPresentationExposed(false);
					break;
				case 7:
					view.setOutputPresentationExposed(true);
					break;
				default:
					break;
				}
				runtime.beginOutputViewMutationBatch();
				runtime.addLine(QStringLiteral("appended %1").arg(step), WorldRuntime::LineOutput, true);
				runtime.endOutputViewMutationBatch();
				QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
				QCoreApplication::processEvents();
				QCoreApplication::processEvents();
				if (step == 6)
					continue;
				QTRY_VERIFY(!view.m_nativeOutputRepaintQueued &&
				            !view.m_nativeRuntimeOutputPresentationQueued &&
				            !view.m_nativeOutputScrollBlitPending);
				const QImage incremental = nativeOutputBackingImage(canvas);
				canvas->update();
				QCoreApplication::sendPostedEvents(canvas->window(), QEvent::UpdateRequest);
				QCoreApplication::processEvents();
				QCOMPARE(incremental, nativeOutputBackingImage(canvas));
			}
			view.setPassiveBufferView(true);
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QVERIFY(view.m_nativeOutputPaintPlan.foregroundOpaque.isEmpty());
			QVERIFY(view.m_nativeOutputPaintPlan.windows.isEmpty());
			view.setRuntime(nullptr);
		}

		/** @brief Confirms hidden surfaces produce no repaint and source-alpha classification preserves color. */
		void nativeOutputCompositionOccludesHiddenSurfaces()
		{
			WorldRuntime runtime;
			WorldView    view;
			view.setRuntime(&runtime);
			QObject::connect(&runtime, &WorldRuntime::miniWindowsChanged, &view,
			                 &WorldView::onMiniWindowsChanged);
			view.resize(760, 460);
			view.show();
			QCOMPARE(runtime.windowCreate(QStringLiteral("lower"), 20, 20, 80, 50, 0,
			                              kMiniWindowAbsoluteLocation, QColor(Qt::red), {}),
			         eOK);
			QCOMPARE(runtime.windowCreate(QStringLiteral("upper"), 10, 10, 120, 90, 0,
			                              kMiniWindowAbsoluteLocation, QColor(Qt::blue), {}),
			         eOK);
			QCOMPARE(runtime.windowShow(QStringLiteral("lower"), true), eOK);
			QCOMPARE(runtime.windowShow(QStringLiteral("upper"), true), eOK);
			view.refreshMiniWindows(true);
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QWidget *const    canvas = view.m_nativeOutputCanvas;
			PaintEventCounter paints;
			canvas->installEventFilter(&paints);
			QCOMPARE(runtime.windowSetPixel(QStringLiteral("lower"), 1, 1, 0x0000ff00), eOK);
			QCoreApplication::sendPostedEvents(&view, QEvent::MetaCall);
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QCOMPARE(paints.count(), 0);
			QVERIFY(view.m_pendingMiniWindowOverlayDirtyRegion.isEmpty());
			QCOMPARE(runtime.windowShow(QStringLiteral("upper"), false), eOK);
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			QTRY_VERIFY(paints.count() > 0);
			const QImage actual = nativeOutputBackingImage(canvas);
			const qreal  ratio  = actual.devicePixelRatio();
			QCOMPARE(actual.pixelColor(qRound(21 * ratio), qRound(21 * ratio)), QColor(Qt::green));
			canvas->removeEventFilter(&paints);
			view.setRuntime(nullptr);
		}

		void nativeOutputRendererTransparentMiniWindowUsesPremultipliedColorKeyCache()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QWidget *const nativeCanvas = view.m_nativeOutputCanvas;
			QVERIFY(nativeCanvas);
			QVERIFY(!nativeCanvas->size().isEmpty());
			MiniWindow &window =
			    appendTestMiniWindow(QStringLiteral("transparent-cache"), QRect(10, 10, 32, 24),
				                     kMiniWindowTransparent, QColor(Qt::magenta));
			QCOMPARE(runtimeForTest()->windowSetPixel(QStringLiteral("transparent-cache"), 1, 1,
			                                          MiniWindowUtils::colorToRef(QColor(Qt::green))),
			         eOK);

			QImage rendered(nativeCanvas->size(), QImage::Format_ARGB32_Premultiplied);
			rendered.fill(Qt::transparent);
			{
				QPainter painter(&rendered);
				view.paintMiniWindows(&painter, false, QRegion(rendered.rect()));
			}

			QVERIFY(!window.transparentSurfaceCache.isNull());
			QCOMPARE(window.transparentSurfaceCache.format(), QImage::Format_ARGB32_Premultiplied);
			QCOMPARE(window.transparentSurfaceCache.pixelColor(0, 0), QColor(0, 0, 0, 0));
			QCOMPARE(window.transparentSurfaceCache.pixelColor(1, 1), QColor(Qt::green));
			resetTestState();
		}

		void nativeOutputRendererMiniWindowDamageStaysWithinChangedWindow()
		{
			resetTestState();

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			const QRect changedRect(20, 20, 80, 50);
			const QRect unchangedRect(280, 180, 100, 70);
			appendTestMiniWindow(QStringLiteral("changed-window"), changedRect, 0, QColor(Qt::red));
			appendTestMiniWindow(QStringLiteral("unchanged-window"), unchangedRect, 0, QColor(Qt::blue));
			view.refreshMiniWindows(true);
			view.m_pendingMiniWindowUnderlayDirtyRegion = {};
			view.m_pendingMiniWindowOverlayDirtyRegion  = {};

			QCOMPARE(runtimeForTest()->windowSetPixel(QStringLiteral("changed-window"), 1, 1,
			                                          MiniWindowUtils::colorToRef(QColor(Qt::green))),
			         eOK);
			view.refreshMiniWindows();

			const QRegion damage = view.m_pendingMiniWindowOverlayDirtyRegion;
			QVERIFY(damage.intersects(changedRect));
			QVERIFY(!damage.intersects(unchangedRect.adjusted(-1, -1, 1, 1)));
			resetTestState();
		}

		void semanticRepaintDeferralNeverSuppressesRequiredWidgetPaints()
		{
			resetTestState();

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QWidget *const nativeCanvas = view.m_nativeOutputCanvas;
			QVERIFY(nativeCanvas);
			QVERIFY(!nativeCanvas->size().isEmpty());

			constexpr QColor currentWorldBackground(17, 43, 71);
			constexpr QColor previousWorldBackground(211, 37, 173);
			constexpr QColor currentWorldMiniWindow(219, 61, 29);
			view.m_outputBackground = currentWorldBackground;

			const QRect overlayRect(24, 24, 96, 56);
			appendTestMiniWindow(QStringLiteral("semantic-paint-probe"), overlayRect, 0,
			                     currentWorldMiniWindow);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			view.setDrawOutputWindowCallbackActive(true);
			QVERIFY(view.m_drawOutputWindowCallbackActive);
			view.queueSemanticOutputRepaint(WorldView::SemanticOutputRepaint::Tail);
			QCOMPARE(view.m_pendingSemanticOutputRepaint, WorldView::SemanticOutputRepaint::Tail);

			QImage nativeImage(nativeCanvas->size(), QImage::Format_ARGB32_Premultiplied);
			nativeImage.fill(previousWorldBackground);
			{
				QPainter painter(&nativeImage);
				nativeCanvas->render(&painter);
			}
			const QPoint nativeSample(nativeCanvas->width() - 2, nativeCanvas->height() - 2);
			QCOMPARE(nativeImage.pixelColor(nativeSample), currentWorldBackground);
			QCOMPARE(nativeImage.pixelColor(overlayRect.center()), currentWorldMiniWindow);

			QCOMPARE(view.m_pendingSemanticOutputRepaint, WorldView::SemanticOutputRepaint::Tail);

			view.m_drawCallbackCompletionsPending = 1;
			view.releaseSemanticOutputRepaint();
			QVERIFY(view.m_drawOutputWindowCallbackActive);
			QCOMPARE(view.m_drawCallbackCompletionsPending, 1);
			QCOMPARE(view.m_pendingSemanticOutputRepaint, WorldView::SemanticOutputRepaint::None);
			view.m_drawCallbackCompletionsPending = 0;
			view.setDrawOutputWindowCallbackActive(false);
			QVERIFY(!view.m_drawOutputWindowCallbackActive);
			resetTestState();
		}

		void nativeOutputRendererMiniWindowHotspotClickStillRoutesToWorldCallback()
		{
			resetTestState();

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			WorldRuntime *const runtime = runtimeForTest();
			installMiniWindowCallbackTrace(*runtime);

			const QRect windowRect(40, 40, 80, 40);
			QVERIFY(outputStack->rect().contains(windowRect.adjusted(0, 0, -1, -1)));

			MiniWindow &window =
			    appendTestMiniWindow(QStringLiteral("native-hotspot"), windowRect, 0, QColor(0, 160, 0));
			QCOMPARE(installTestMiniWindowHotspot(*runtime, window, QStringLiteral("hotspot_main"),
			                                      QRect(QPoint(0, 0), windowRect.size()),
			                                      QStringLiteral("on_hotspot_down"), {},
			                                      QStringLiteral("on_hotspot_up")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint clickInStack = windowRect.center();
			QVERIFY(outputStack->rect().contains(clickInStack));

			QTest::mouseClick(outputStack, Qt::LeftButton, Qt::NoModifier, clickInStack);
			QTRY_COMPARE(miniWindowCallbackTrace(*runtime).size(), 2);
			const auto trace = miniWindowCallbackTrace(*runtime);
			QCOMPARE(trace.at(0).functionName, QStringLiteral("on_hotspot_down"));
			QCOMPARE(trace.at(0).hotspotId, QStringLiteral("hotspot_main"));
			QCOMPARE(trace.at(1).functionName, QStringLiteral("on_hotspot_up"));
			QCOMPARE(trace.at(1).hotspotId, QStringLiteral("hotspot_main"));
			resetTestState();
		}

		void nativeOutputRendererStationaryHoverRefreshDoesNotRepeatMouseOverCallback()
		{
			resetTestState();

			WorldView view;
			setTestRuntime(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			WorldRuntime *const runtime = runtimeForTest();
			installMiniWindowCallbackTrace(*runtime);

			constexpr QRect windowRect(40, 40, 80, 40);
			MiniWindow     &window =
			    appendTestMiniWindow(QStringLiteral("stationary-hover"), windowRect, 0, QColor(0, 160, 0));
			QCOMPARE(runtime->windowAddHotspot(window.name, QStringLiteral("repeat-hover"), 0, 0,
			                                   windowRect.width(), windowRect.height(),
			                                   QStringLiteral("on_hotspot_over"), {}, {}, {}, {}, {}, 0, 0x01,
			                                   {}),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			QTest::mouseMove(outputStack, windowRect.center());
			QCOMPARE(miniWindowCallbackTrace(*runtime).size(), 1);
			view.recheckMiniWindowHover();
			QCOMPARE(miniWindowCallbackTrace(*runtime).size(), 1);
			resetTestState();
		}

		void miniWindowMouseLeaveClearsTooltipOwnedByHoveredHotspot()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			WorldRuntime *const runtime    = runtimeForTest();
			const QString       windowName = QStringLiteral("tooltip-leave");
			const QString       hotspotId  = QStringLiteral("hovered");
			MiniWindow         &window =
			    appendTestMiniWindow(windowName, QRect(40, 40, 80, 40), 0, QColor(0, 160, 0));
			QCOMPARE(runtime->windowAddHotspot(windowName, hotspotId, 0, 0, 80, 40, {}, {}, {}, {}, {},
			                                   QStringLiteral("tooltip"), 0, 0, {}),
			         eOK);
			const auto hotspot = window.hotspots.constFind(hotspotId);
			QVERIFY(hotspot != window.hotspots.constEnd());
			window.mouseOverHotspot = hotspotId;
			view.m_hoverWindowName  = windowName;
			view.scheduleMiniWindowHotspotTooltip(window, hotspotId, *hotspot, QStringLiteral("tooltip"),
			                                      QPoint(80, 80));
			view.showScheduledHotspotTooltip();
			QCOMPARE(view.m_activeTooltipWindowName, windowName);
			QCOMPARE(view.m_tooltipHotspot, hotspotId);

			QVERIFY(view.handleMiniWindowMouseLeave());
			QVERIFY(view.m_activeTooltipWindowName.isEmpty());
			QVERIFY(view.m_tooltipHotspot.isEmpty());
			QCOMPARE(view.m_activeTooltipHotspotInstanceId, quint64{0});
			resetTestState();
		}

		void miniWindowMouseMoveRehitsAfterCancellationDeletesTargetWindow()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();
			runtime->setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
			runtime->setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
			WorldRuntimeTestAccess::initializeLuaScriptText(*runtime, QStringLiteral(R"lua(
function delete_move_target(flags, hotspot_id)
	SetVariable("delete_move_target_result", tostring(WindowDelete("move-target")))
end

function mark_deleted_move_target(flags, hotspot_id)
	SetVariable("deleted_move_target_callback", hotspot_id)
end
)lua"));

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			MiniWindow &source = appendTestMiniWindow(QStringLiteral("move-source"), QRect(40, 40, 80, 40), 0,
			                                          QColor(0, 160, 0));
			MiniWindow &target = appendTestMiniWindow(QStringLiteral("move-target"), QRect(160, 40, 80, 40),
			                                          0, QColor(160, 0, 0));
			QCOMPARE(runtime->windowAddHotspot(source.name, QStringLiteral("source"), 0, 0, 80, 40, {},
			                                   QStringLiteral("delete_move_target"), {}, {}, {}, {}, 0, 0,
			                                   {}),
			         eOK);
			QCOMPARE(runtime->windowAddHotspot(target.name, QStringLiteral("target"), 0, 0, 80, 40,
			                                   QStringLiteral("mark_deleted_move_target"), {}, {}, {}, {}, {},
			                                   0, 0, {}),
			         eOK);
			source.mouseOverHotspot = QStringLiteral("source");
			view.m_hoverWindowName  = source.name;

			const QPoint targetPoint = target.rect.center();
			QMouseEvent  moveEvent(QEvent::MouseMove, QPointF(targetPoint), QPointF(targetPoint),
			                       QPointF(outputStack->mapToGlobal(targetPoint)), Qt::NoButton, Qt::NoButton,
			                       Qt::NoModifier);
			QVERIFY(view.handleMiniWindowMouseMove(&moveEvent, outputStack));
			QVERIFY(!WorldRuntimeTestAccess::miniWindow(*runtime, QStringLiteral("move-target")));
			QString callbackValue;
			QVERIFY(!runtime->findVariable(QStringLiteral("deleted_move_target_callback"), callbackValue));
			QVERIFY(view.m_hoverWindowName.isEmpty());
			resetTestState();
		}

		void miniWindowMouseMoveRehitsAfterCancellationDeletesTargetHotspot()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();
			runtime->setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
			runtime->setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
			WorldRuntimeTestAccess::initializeLuaScriptText(*runtime, QStringLiteral(R"lua(
function delete_later_hotspot(flags, hotspot_id)
	SetVariable("delete_later_hotspot_result",
		tostring(WindowDeleteHotspot("hotspot-mutation", "later")))
end

function mark_deleted_hotspot(flags, hotspot_id)
	SetVariable("deleted_hotspot_callback", hotspot_id)
end
)lua"));

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			constexpr QRect windowRect(40, 120, 100, 40);
			MiniWindow     &window =
			    appendTestMiniWindow(QStringLiteral("hotspot-mutation"), windowRect, 0, QColor(0, 160, 0));
			QCOMPARE(runtime->windowAddHotspot(window.name, QStringLiteral("earlier"), 0, 0, 50, 40, {},
			                                   QStringLiteral("delete_later_hotspot"), {}, {}, {}, {}, 0, 0,
			                                   {}),
			         eOK);
			QCOMPARE(runtime->windowAddHotspot(window.name, QStringLiteral("later"), 50, 0, 100, 40,
			                                   QStringLiteral("mark_deleted_hotspot"), {}, {}, {}, {}, {}, 0,
			                                   0, {}),
			         eOK);
			QCoreApplication::processEvents();
			window.mouseOverHotspot = QStringLiteral("earlier");
			view.m_hoverWindowName  = window.name;

			const QPoint targetPoint = windowRect.topLeft() + QPoint(75, 20);
			QMouseEvent  moveEvent(QEvent::MouseMove, QPointF(targetPoint), QPointF(targetPoint),
			                       QPointF(outputStack->mapToGlobal(targetPoint)), Qt::NoButton, Qt::NoButton,
			                       Qt::NoModifier);
			QVERIFY(view.handleMiniWindowMouseMove(&moveEvent, outputStack));
			QVERIFY(!runtime->windowHotspotInfo(window.name, QStringLiteral("later"), 1).isValid());
			QString callbackValue;
			QVERIFY(!runtime->findVariable(QStringLiteral("deleted_hotspot_callback"), callbackValue));
			QVERIFY(window.mouseOverHotspot.isEmpty());
			resetTestState();
		}

		void miniWindowMousePressRehitsAfterCancellationDeletesTargetWindow()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();
			runtime->setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
			runtime->setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
			WorldRuntimeTestAccess::initializeLuaScriptText(*runtime, QStringLiteral(R"lua(
function delete_press_target(flags, hotspot_id)
	WindowDelete("press-target")
end

function mark_deleted_press_target(flags, hotspot_id)
	SetVariable("deleted_press_target_callback", hotspot_id)
end
)lua"));

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			MiniWindow &source = appendTestMiniWindow(QStringLiteral("press-source"), QRect(40, 200, 80, 40),
			                                          0, QColor(0, 160, 0));
			MiniWindow &target = appendTestMiniWindow(QStringLiteral("press-target"), QRect(160, 200, 80, 40),
			                                          0, QColor(160, 0, 0));
			QCOMPARE(runtime->windowAddHotspot(source.name, QStringLiteral("source"), 0, 0, 80, 40, {},
			                                   QStringLiteral("delete_press_target"), {}, {}, {}, {}, 0, 0,
			                                   {}),
			         eOK);
			QCOMPARE(runtime->windowAddHotspot(target.name, QStringLiteral("target"), 0, 0, 80, 40, {}, {},
			                                   QStringLiteral("mark_deleted_press_target"), {}, {}, {}, 0, 0,
			                                   {}),
			         eOK);
			source.mouseOverHotspot = QStringLiteral("source");
			view.m_hoverWindowName  = source.name;

			const QPoint targetPoint = target.rect.center();
			QMouseEvent  pressEvent(QEvent::MouseButtonPress, QPointF(targetPoint), QPointF(targetPoint),
			                        QPointF(outputStack->mapToGlobal(targetPoint)), Qt::LeftButton,
			                        Qt::LeftButton, Qt::NoModifier);
			QVERIFY(!view.handleMiniWindowMousePress(&pressEvent, false, outputStack));
			QVERIFY(!WorldRuntimeTestAccess::miniWindow(*runtime, QStringLiteral("press-target")));
			QVERIFY(!view.isMiniWindowCaptureActive());
			QString callbackValue;
			QVERIFY(!runtime->findVariable(QStringLiteral("deleted_press_target_callback"), callbackValue));
			resetTestState();
		}

		void miniWindowMouseReleaseRehitsAfterCancellationDeletesWindowUnderPointer()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();
			runtime->setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
			runtime->setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
			WorldRuntimeTestAccess::initializeLuaScriptText(*runtime, QStringLiteral(R"lua(
function delete_release_target(flags, hotspot_id)
	SetVariable("delete_release_target_result", tostring(WindowDelete("release-target")))
end
)lua"));

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			const QString pressedWindowName = QStringLiteral("release-source");
			const QString targetWindowName  = QStringLiteral("release-target");
			const QRect   pressedWindowRect(40, 40, 80, 40);
			const QRect   targetWindowRect(160, 40, 80, 40);
			static_cast<void>(
			    appendTestMiniWindow(pressedWindowName, pressedWindowRect, 0, QColor(0, 160, 0)));
			static_cast<void>(appendTestMiniWindow(targetWindowName, targetWindowRect, 0, QColor(160, 0, 0)));
			QCOMPARE(runtime->windowAddHotspot(pressedWindowName, QStringLiteral("pressed"), 0, 0, 80, 40, {},
			                                   {}, {}, QStringLiteral("delete_release_target"), {}, {}, 0, 0,
			                                   {}),
			         eOK);
			QCOMPARE(runtime->windowAddHotspot(targetWindowName, QStringLiteral("target"), 0, 0, 80, 40, {},
			                                   {}, {}, {}, {}, {}, 0, 0, {}),
			         eOK);
			QCoreApplication::processEvents();

			MiniWindow *const pressedWindow = WorldRuntimeTestAccess::miniWindow(*runtime, pressedWindowName);
			QVERIFY(pressedWindow);
			const QPoint pressPoint = pressedWindow->rect.center();
			QVERIFY(outputStack->rect().contains(pressPoint));
			QString hitHotspotId;
			QString hitWindowName;
			QVERIFY(view.hitTestMiniWindow(pressPoint, hitHotspotId, hitWindowName, true));
			QCOMPARE(hitWindowName, pressedWindowName);
			QCOMPARE(hitHotspotId, QStringLiteral("pressed"));
			QMouseEvent pressEvent(QEvent::MouseButtonPress, QPointF(pressPoint), QPointF(pressPoint),
			                       QPointF(outputStack->mapToGlobal(pressPoint)), Qt::LeftButton,
			                       Qt::LeftButton, Qt::NoModifier);
			QVERIFY(view.handleMiniWindowMousePress(&pressEvent, false, outputStack));
			QVERIFY(view.isMiniWindowCaptureActive());
			MiniWindow *const targetWindow = WorldRuntimeTestAccess::miniWindow(*runtime, targetWindowName);
			QVERIFY(targetWindow);
			sendMiniWindowMouseRelease(outputStack, outputStack, targetWindow->rect.center());
			QVERIFY(!view.isMiniWindowCaptureActive());
			QVERIFY(!WorldRuntimeTestAccess::miniWindow(*runtime, QStringLiteral("release-target")));
			QVERIFY(view.m_hoverWindowName.isEmpty());
			resetTestState();
		}

		void luaCallbackHotspotAdditionRechecksAfterLayout()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();
			runtime->setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
			runtime->setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
			WorldRuntimeTestAccess::initializeLuaScriptText(*runtime, QStringLiteral(R"lua(
function build_hover_window(flags, hotspot_id)
	WindowCreate("callback-hover", 40, 40, 80, 40, 0, 2, 0)
	WindowShow("callback-hover", true)
	WindowAddHotspot("callback-hover", "added-under-pointer", 0, 0, 80, 40,
		"on_callback_added_hover", "", "", "", "", "callback tooltip", 0, 0)
end

function on_callback_added_hover(flags, hotspot_id)
	SetVariable("callback_added_hover", hotspot_id)
	local count = tonumber(GetVariable("callback_added_hover_count") or "0") or 0
	SetVariable("callback_added_hover_count", tostring(count + 1))
	local missing_result = WindowAddHotspot("missing-callback-window", "missing", 0, 0, 1, 1,
		"", "", "", "", "", "", 0, 0)
	SetVariable("callback_added_hover_missing_result", string.format("%.0f", missing_result))
	local result = WindowAddHotspot("callback-hover", "added-under-pointer", 0, 0, 80, 40,
		"on_callback_added_hover", "", "", "", "", "callback tooltip", 0, 0)
	SetVariable("callback_added_hover_add_result", string.format("%.0f", result))
end
)lua"));

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			constexpr QRect windowRect(40, 40, 80, 40);
			const QPoint    pointerPosition = windowRect.center();
			QMouseEvent pointerEvent(QEvent::MouseMove, QPointF(pointerPosition), QPointF(pointerPosition),
			                         QPointF(outputStack->mapToGlobal(pointerPosition)), Qt::NoButton,
			                         Qt::NoButton, Qt::NoModifier);
			QVERIFY(!view.handleMiniWindowMouseMove(&pointerEvent, outputStack));
			QVERIFY(view.hasLastMousePosition());

			WorldRuntimeTestAccess::dispatchWorldHotspotCallback(*runtime,
			                                                     QStringLiteral("build_hover_window"));
			QString callbackHotspotId;
			QVERIFY(!runtime->findVariable(QStringLiteral("callback_added_hover"), callbackHotspotId));
			QCoreApplication::processEvents();

			QVERIFY(runtime->findVariable(QStringLiteral("callback_added_hover"), callbackHotspotId));
			QCOMPARE(callbackHotspotId, QStringLiteral("added-under-pointer"));
			QString hoverCount;
			QVERIFY(runtime->findVariable(QStringLiteral("callback_added_hover_count"), hoverCount));
			QCOMPARE(hoverCount, QStringLiteral("1"));
			QString addResult;
			QVERIFY(runtime->findVariable(QStringLiteral("callback_added_hover_add_result"), addResult));
			QCOMPARE(addResult, QString::number(eItemInUse));
			QString missingResult;
			QVERIFY(
			    runtime->findVariable(QStringLiteral("callback_added_hover_missing_result"), missingResult));
			QCOMPARE(missingResult, QString::number(eNoSuchWindow));
			QCOMPARE(view.m_pendingTooltipGlobalPos, outputStack->mapToGlobal(pointerPosition));
			resetTestState();
		}

		void luaCallbackWindowOutputTextHotspotRechecksAfterLayout()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			constexpr QRect windowRect(180, 40, 200, 60);
			QCOMPARE(runtime->windowCreate(QStringLiteral("callback-output"), windowRect.left(),
			                               windowRect.top(), windowRect.width(), windowRect.height(), 0,
			                               kMiniWindowAbsoluteLocation, QColor(Qt::black), {}),
			         eOK);
			QCOMPARE(runtime->windowShow(QStringLiteral("callback-output"), true), eOK);
			QCOMPARE(runtime->windowFont(QStringLiteral("callback-output"), QStringLiteral("font"),
			                             QStringLiteral("DejaVu Sans Mono"), 10.0, false, false, false, false,
			                             0, 0),
			         eOK);
			runtime->setWorldAttribute(QStringLiteral("use_mxp"), QStringLiteral("2"));
			runtime->setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
			runtime->setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
			WorldRuntimeTestAccess::initializeLuaScriptText(*runtime, QStringLiteral(R"lua(
function render_callback_output(flags, hotspot_id)
	local marker = string.char(3)
	local terminator = string.char(4)
	WindowOutputText("callback-output", "font",
		marker .. "send href=\"look\"" .. terminator .. "Link" .. marker .. "/send" .. terminator,
		0, 0, 199, 59, 0xFFFFFF, "on_callback_output_click", "generated")
end

function on_callback_output_click(flags, hotspot_id)
end
)lua"));

			const QPoint pointerPosition = windowRect.topLeft() + QPoint(2, 2);
			QMouseEvent  pointerEvent(QEvent::MouseMove, QPointF(pointerPosition), QPointF(pointerPosition),
			                          QPointF(outputStack->mapToGlobal(pointerPosition)), Qt::NoButton,
			                          Qt::NoButton, Qt::NoModifier);
			static_cast<void>(view.handleMiniWindowMouseMove(&pointerEvent, outputStack));
			QVERIFY(view.hasLastMousePosition());
			WorldRuntimeTestAccess::dispatchWorldHotspotCallback(*runtime,
			                                                     QStringLiteral("render_callback_output"));

			MiniWindow *window =
			    WorldRuntimeTestAccess::miniWindow(*runtime, QStringLiteral("callback-output"));
			QVERIFY(window);
			QCOMPARE(window->hotspots.size(), 1);
			const auto generatedHotspot = window->hotspots.constBegin();
			QVERIFY(generatedHotspot->rect.contains(pointerPosition - windowRect.topLeft()));
			const QString &generatedHotspotId = generatedHotspot.key();
			QVERIFY(window->mouseOverHotspot.isEmpty());
			QCoreApplication::processEvents();
			QCOMPARE(window->mouseOverHotspot, generatedHotspotId);
			resetTestState();
		}

		void luaCallbackUnrelatedHotspotAdditionDoesNotRecheckHover()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();
			runtime->setWorldAttribute(QStringLiteral("enable_scripts"), QStringLiteral("y"));
			runtime->setWorldAttribute(QStringLiteral("script_language"), QStringLiteral("Lua"));
			WorldRuntimeTestAccess::initializeLuaScriptText(*runtime, QStringLiteral(R"lua(
function on_existing_hover(flags, hotspot_id)
	local count = tonumber(GetVariable("existing_hover_count") or "0") or 0
	SetVariable("existing_hover_count", tostring(count + 1))
end

function add_unrelated_hotspot(flags, hotspot_id)
	WindowAddHotspot("callback-unrelated", "unrelated", 0, 0, 10, 10,
		"", "", "", "", "", "", 0, 0)
end
)lua"));

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			constexpr QRect windowRect(40, 120, 100, 60);
			MiniWindow     &window =
			    appendTestMiniWindow(QStringLiteral("callback-unrelated"), windowRect, 0, QColor(0, 160, 0));
			QCOMPARE(runtime->windowAddHotspot(window.name, QStringLiteral("existing"), 30, 20, 80, 50,
			                                   QStringLiteral("on_existing_hover"), {}, {}, {}, {}, {}, 0, 0,
			                                   {}),
			         eOK);
			const QPoint pointerPosition = windowRect.topLeft() + QPoint(50, 30);
			QTest::mouseMove(outputStack, pointerPosition);
			QString hoverCount;
			QVERIFY(runtime->findVariable(QStringLiteral("existing_hover_count"), hoverCount));
			QCOMPARE(hoverCount, QStringLiteral("1"));
			const int mouseUpdateBeforeAddition = window.lastMouseUpdate;

			WorldRuntimeTestAccess::dispatchWorldHotspotCallback(*runtime,
			                                                     QStringLiteral("add_unrelated_hotspot"));
			QCoreApplication::processEvents();
			QCOMPARE(window.lastMouseUpdate, mouseUpdateBeforeAddition);
			QVERIFY(runtime->findVariable(QStringLiteral("existing_hover_count"), hoverCount));
			QCOMPARE(hoverCount, QStringLiteral("1"));
			resetTestState();
		}

		void miniWindowHoverCheckWaitsForCurrentViewBindingLayout()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();
			installMiniWindowCallbackTrace(*runtime);

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			constexpr QPoint pointerPosition(80, 260);
			QMouseEvent pointerEvent(QEvent::MouseMove, QPointF(pointerPosition), QPointF(pointerPosition),
			                         QPointF(outputStack->mapToGlobal(pointerPosition)), Qt::NoButton,
			                         Qt::NoButton, Qt::NoModifier);
			QVERIFY(!view.handleMiniWindowMouseMove(&pointerEvent, outputStack));

			constexpr QRect oldWindowRect(300, 260, 40, 30);
			MiniWindow     &oldWindow = appendTestMiniWindow(QStringLiteral("old-binding-candidate"),
			                                                 oldWindowRect, 0, QColor(Qt::black));
			QCOMPARE(runtime->windowAddHotspot(oldWindow.name, QStringLiteral("old"), 0, 0,
			                                   oldWindowRect.width(), oldWindowRect.height(),
			                                   QStringLiteral("on_hotspot_over"), {}, {}, {}, {}, {}, 0, 0,
			                                   {}),
			         eOK);
			runtime->setView(nullptr);
			runtime->setView(&view);

			constexpr QRect newWindowRect(380, 260, 40, 30);
			MiniWindow     &newWindow = appendTestMiniWindow(QStringLiteral("current-binding-candidate"),
			                                                 newWindowRect, 0, QColor(Qt::black));
			QCOMPARE(runtime->windowAddHotspot(newWindow.name, QStringLiteral("current"), 0, 0,
			                                   newWindowRect.width(), newWindowRect.height(),
			                                   QStringLiteral("on_hotspot_over"), {}, {}, {}, {}, {}, 0, 0,
			                                   {}),
			         eOK);
			QMetaObject::invokeMethod(
			    runtime,
			    [runtime]
			    {
				    static_cast<void>(runtime->windowPosition(QStringLiteral("current-binding-candidate"), 60,
					                                          245, 0, kMiniWindowAbsoluteLocation));
			    },
			    Qt::QueuedConnection);

			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			const auto trace = miniWindowCallbackTrace(*runtime);
			QCOMPARE(trace.size(), 1);
			QCOMPARE(trace.constFirst().hotspotId, QStringLiteral("current"));
			resetTestState();
		}

		void nativeOutputRendererMovingExistingHotspotDoesNotSynthesizeMouseMove()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();
			installMiniWindowCallbackTrace(*runtime);

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			constexpr QRect windowRect(40, 40, 100, 60);
			MiniWindow     &window =
			    appendTestMiniWindow(QStringLiteral("moved-hotspot"), windowRect, 0, QColor(0, 160, 0));
			QCOMPARE(runtime->windowAddHotspot(window.name, QStringLiteral("existing"), 0, 0, 10, 10,
			                                   QStringLiteral("on_hotspot_over"), {}, {}, {}, {}, {}, 0, 0,
			                                   {}),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();
			const QPoint stationaryPoint = windowRect.topLeft() + QPoint(50, 30);
			QTest::mouseMove(outputStack, stationaryPoint);
			QVERIFY(miniWindowCallbackTrace(*runtime).isEmpty());

			QCOMPARE(runtime->windowMoveHotspot(window.name, QStringLiteral("existing"), 40, 20, 70, 50),
			         eOK);
			QCoreApplication::processEvents();
			QVERIFY(miniWindowCallbackTrace(*runtime).isEmpty());
			QVERIFY(window.mouseOverHotspot.isEmpty());
			resetTestState();
		}

		void miniWindowHotspotMutationClearsOwnedTooltipState()
		{
			resetTestState();

			WorldView     view;
			WorldRuntime *runtime = runtimeForTest();
			setTestRuntime(view, runtime);
			const QString windowName = QStringLiteral("tooltip-owner");
			const QString hotspotId  = QStringLiteral("tooltip-hotspot");
			QCOMPARE(runtime->windowCreate(windowName, 0, 0, 40, 30, 0, kMiniWindowAbsoluteLocation,
			                               QColor(Qt::black), {}),
			         eOK);
			QCOMPARE(runtime->windowAddHotspot(windowName, hotspotId, 0, 0, 40, 30, {}, {}, {}, {}, {},
			                                   QStringLiteral("old tooltip"), 0, 0, {}),
			         eOK);
			MiniWindow *window = WorldRuntimeTestAccess::miniWindow(*runtime, windowName);
			QVERIFY(window);
			const auto hotspotIt = window->hotspots.constFind(hotspotId);
			QVERIFY(hotspotIt != window->hotspots.constEnd());

			view.scheduleMiniWindowHotspotTooltip(*window, hotspotId, *hotspotIt,
			                                      QStringLiteral("old tooltip"), QPoint(20, 20));
			QCOMPARE(view.m_pendingTooltipWindowName, windowName);
			QCOMPARE(view.m_pendingTooltipHotspotInstanceId, hotspotIt->instanceId);
			QCOMPARE(runtime->windowHotspotTooltip(windowName, hotspotId, {}), eOK);
			QVERIFY(view.m_pendingTooltipText.isEmpty());
			QVERIFY(view.m_pendingTooltipWindowName.isEmpty());
			QCOMPARE(view.m_pendingTooltipHotspotInstanceId, quint64{0});

			QCOMPARE(runtime->windowHotspotTooltip(windowName, hotspotId, QStringLiteral("visible tooltip")),
			         eOK);
			window = WorldRuntimeTestAccess::miniWindow(*runtime, windowName);
			QVERIFY(window);
			const auto visibleHotspot = window->hotspots.constFind(hotspotId);
			QVERIFY(visibleHotspot != window->hotspots.constEnd());
			view.scheduleMiniWindowHotspotTooltip(*window, hotspotId, *visibleHotspot,
			                                      QStringLiteral("visible tooltip"), QPoint(20, 20));
			view.showScheduledHotspotTooltip();
			QCOMPARE(view.m_activeTooltipWindowName, windowName);
			QCOMPARE(view.m_activeTooltipHotspotInstanceId, visibleHotspot->instanceId);
			QCOMPARE(runtime->windowDeleteHotspot(windowName, hotspotId), eOK);
			QVERIFY(view.m_activeTooltipText.isEmpty());
			QVERIFY(view.m_activeTooltipWindowName.isEmpty());
			QCOMPARE(view.m_activeTooltipHotspotInstanceId, quint64{0});

			QCOMPARE(runtime->windowAddHotspot(windowName, hotspotId, 0, 0, 40, 30, {}, {}, {}, {}, {},
			                                   QStringLiteral("callback tooltip"), 0, 0, {}),
			         eOK);
			window = WorldRuntimeTestAccess::miniWindow(*runtime, windowName);
			QVERIFY(window);
			window->mouseOverHotspot   = hotspotId;
			const auto callbackHotspot = window->hotspots.constFind(hotspotId);
			QVERIFY(callbackHotspot != window->hotspots.constEnd());
			view.scheduleMiniWindowHotspotTooltip(*window, hotspotId, *callbackHotspot,
			                                      QStringLiteral("callback tooltip"), QPoint(20, 20));
			MiniWindow callbackShadow = window->detachedImageCopy();
			QCOMPARE(MiniWindowUtils::deleteHotspot(callbackShadow, hotspotId), eOK);
			QHash<QString, MiniWindow> committedWindows;
			committedWindows.insert(windowName, std::move(callbackShadow));
			WorldRuntimeTestAccess::commitLuaCallbackMiniWindowStates(*runtime, std::move(committedWindows),
			                                                          {}, {});
			QVERIFY(view.m_pendingTooltipText.isEmpty());
			QVERIFY(view.m_pendingTooltipWindowName.isEmpty());
			QCOMPARE(view.m_pendingTooltipHotspotInstanceId, quint64{0});
			resetTestState();
		}

		void nativeOutputRendererRightButtonMouseUpRoutesHotspotCallback()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			WorldRuntime *const runtime = runtimeForTest();
			installMiniWindowCallbackTrace(*runtime);

			const QRect windowRect(40, 40, 80, 40);
			QVERIFY(outputStack->rect().contains(windowRect.adjusted(0, 0, -1, -1)));

			MiniWindow &window = appendTestMiniWindow(QStringLiteral("native-right-hotspot"), windowRect, 0,
			                                          QColor(0, 160, 0));
			QCOMPARE(installTestMiniWindowHotspot(*runtime, window, QStringLiteral("hotspot_context"),
			                                      QRect(QPoint(0, 0), windowRect.size()),
			                                      QStringLiteral("on_right_hotspot_down"), {},
			                                      QStringLiteral("on_right_hotspot_up")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint clickInStack = windowRect.center();
			QVERIFY(outputStack->rect().contains(clickInStack));

			QTest::mouseClick(outputStack, Qt::RightButton, Qt::NoModifier, clickInStack);
			QTRY_COMPARE(miniWindowCallbackTrace(*runtime).size(), 2);
			const auto trace = miniWindowCallbackTrace(*runtime);
			QCOMPARE(trace.at(0).functionName, QStringLiteral("on_right_hotspot_down"));
			QCOMPARE(trace.at(0).hotspotId, QStringLiteral("hotspot_context"));
			QCOMPARE(trace.at(1).functionName, QStringLiteral("on_right_hotspot_up"));
			QCOMPARE(trace.at(1).hotspotId, QStringLiteral("hotspot_context"));
			resetTestState();
		}

		void nativeOutputRendererOverlayMiniWindowMoveClearsOldBounds()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);

			constexpr QColor overlayColour(220, 30, 40, 255);
			const QRect      oldRect(24, 24, 90, 48);
			const QRect      newRect(180, 120, 90, 48);
			MiniWindow      &window =
			    appendTestMiniWindow(QStringLiteral("native-overlay-move"), oldRect, 0, overlayColour);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();
			outputStack->update();
			QCoreApplication::processEvents();

			QTRY_VERIFY(widgetRectMostlyMatchesColor(outputStack, oldRect, overlayColour, 80));

			QCOMPARE(
			    runtimeForTest()->windowPosition(window.name, newRect.left(), newRect.top(), 0, window.flags),
			    eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();
			outputStack->update();
			QCoreApplication::processEvents();

			const int oldPixels = oldRect.width() * oldRect.height();
			QVERIFY(countWidgetPixelsNearColor(outputStack, oldRect, overlayColour) * 4 < oldPixels);
			QTRY_VERIFY(widgetRectMostlyMatchesColor(outputStack, newRect, overlayColour, 80));
			resetTestState();
		}

		void nativeOutputRendererFastMiniWindowDragRepaintsCapturedOverlay()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);

			const QRect viewportInStack(viewport->mapTo(outputStack, QPoint(0, 0)), viewport->size());
			QVERIFY(viewportInStack.width() > 260);
			QVERIFY(viewportInStack.height() > 160);

			constexpr QColor overlayColour(30, 170, 60, 255);
			const QRect      startRect(viewportInStack.left() + 24, viewportInStack.top() + 24, 100, 56);
			MiniWindow      &window =
			    appendTestMiniWindow(QStringLiteral("native-fast-drag"), startRect, 0, overlayColour);
			QCOMPARE(installTestMiniWindowHotspot(*runtimeForTest(), window, QStringLiteral("drag"),
			                                      QRect(QPoint(0, 0), startRect.size()), {}, {}, {},
			                                      QStringLiteral("drag_test_move")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint pressInStack    = startRect.center();
			const QPoint pressInViewport = viewport->mapFrom(outputStack, pressInStack);
			QVERIFY(viewport->rect().contains(pressInViewport));
			installMiniWindowMoveCallback(*runtimeForTest(), window.name, pressInStack - startRect.topLeft(),
			                              window.flags);
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, pressInViewport);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isMiniWindowCaptureActive());

			const QVector<QPoint> dragPoints{
			    QPoint(viewportInStack.left() + 210, viewportInStack.top() + 42),
			    QPoint(viewportInStack.left() + 80, viewportInStack.top() + 134),
			    QPoint(viewportInStack.left() + 236, viewportInStack.top() + 142),
			};
			for (const QPoint &pointInStack : dragPoints)
			{
				const QPoint local  = viewport->mapFrom(outputStack, pointInStack);
				const QPoint global = viewport->mapToGlobal(local);
				QMouseEvent  moveEvent(QEvent::MouseMove, QPointF(local), QPointF(local), QPointF(global),
				                       Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
				QCoreApplication::sendEvent(viewport, &moveEvent);
				QCoreApplication::processEvents();
			}

			QCoreApplication::processEvents();
			const QRect expectedRect(dragPoints.constLast() - (pressInStack - startRect.topLeft()),
			                         startRect.size());
			QTRY_COMPARE(window.rect, expectedRect);
			QTRY_VERIFY(widgetRectMostlyMatchesColor(outputStack, window.rect, overlayColour, 80));

			const QPoint releaseLocal = viewport->mapFrom(outputStack, dragPoints.constLast());
			QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, releaseLocal);
			QCoreApplication::processEvents();
			QTRY_VERIFY(!view.isMiniWindowCaptureActive());
			resetTestState();
		}

		void nativeOutputRendererMiniWindowCaptureRoutesEventsFromSiblingWidget()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);

			const QRect viewportInStack(viewport->mapTo(outputStack, QPoint(0, 0)), viewport->size());
			QVERIFY(viewportInStack.width() > 260);
			QVERIFY(viewportInStack.height() > 160);

			constexpr QColor overlayColour(30, 170, 60, 255);
			const QRect      startRect(viewportInStack.left() + 24, viewportInStack.top() + 24, 100, 56);
			MiniWindow &window = appendTestMiniWindow(QStringLiteral("native-sibling-routed-drag"), startRect,
			                                          0, overlayColour);
			QCOMPARE(installTestMiniWindowHotspot(*runtimeForTest(), window, QStringLiteral("drag"),
			                                      QRect(QPoint(0, 0), startRect.size()), {}, {}, {},
			                                      QStringLiteral("drag_test_move")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint pressInStack    = startRect.center();
			const QPoint pressInViewport = viewport->mapFrom(outputStack, pressInStack);
			QVERIFY(viewport->rect().contains(pressInViewport));
			installMiniWindowMoveCallback(*runtimeForTest(), window.name, pressInStack - startRect.topLeft(),
			                              window.flags);
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, pressInViewport);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isMiniWindowCaptureActive());

			const QPoint moveInStack = QPoint(viewportInStack.left() + 220, viewportInStack.top() + 90);
			const QPoint moveGlobal  = outputStack->mapToGlobal(moveInStack);
			const QPoint moveInInput = input->mapFromGlobal(moveGlobal);
			QMouseEvent  moveEvent(QEvent::MouseMove, QPointF(moveInInput), QPointF(moveInInput),
			                       QPointF(moveGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(input, &moveEvent);
			QCoreApplication::processEvents();

			QCOMPARE(window.clientMousePosition, moveInStack);
			QTRY_COMPARE(window.rect,
			             QRect(moveInStack - (pressInStack - startRect.topLeft()), startRect.size()));
			QTRY_VERIFY(widgetRectMostlyMatchesColor(outputStack, window.rect, overlayColour, 80));

			QMouseEvent releaseEvent(QEvent::MouseButtonRelease, QPointF(moveInInput), QPointF(moveInInput),
			                         QPointF(moveGlobal), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			QCoreApplication::sendEvent(input, &releaseEvent);
			QCoreApplication::processEvents();
			QTRY_VERIFY(!view.isMiniWindowCaptureActive());
			resetTestState();
		}

		void nativeOutputRendererMiniWindowResizeHotspotUsesPressOrigin()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);

			const QRect viewportInStack(viewport->mapTo(outputStack, QPoint(0, 0)), viewport->size());
			QVERIFY(viewportInStack.width() > 260);
			QVERIFY(viewportInStack.height() > 160);

			constexpr QColor    overlayColour(40, 90, 210, 255);
			const QRect         startRect(viewportInStack.left() + 30, viewportInStack.top() + 30, 96, 54);
			WorldRuntime *const runtime = runtimeForTest();
			installMiniWindowResizeCallbacks(*runtime, QStringLiteral("native-resize-drag"), overlayColour);
			MiniWindow &window =
			    appendTestMiniWindow(QStringLiteral("native-resize-drag"), startRect, 0, overlayColour);
			QCOMPARE(installTestMiniWindowHotspot(
			             *runtime, window, QStringLiteral("resize"),
			             QRect(startRect.width() - 12, startRect.height() - 12, 12, 12),
			             QStringLiteral("drag_test_resize_down"), {}, {}, QStringLiteral("drag_test_resize")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint pressInStack    = QPoint(startRect.right() - 2, startRect.bottom() - 2);
			const QPoint pressInViewport = viewport->mapFrom(outputStack, pressInStack);
			QVERIFY(viewport->rect().contains(pressInViewport));
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, pressInViewport);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isMiniWindowCaptureActive());
			QCOMPARE(window.rect, startRect);
			QString pressPosition;
			QTRY_VERIFY(runtime->findVariable(QStringLiteral("test_miniwindow_resize_press"), pressPosition));
			QCOMPARE(pressPosition, QStringLiteral("%1:%2").arg(pressInStack.x()).arg(pressInStack.y()));

			const QPoint firstMoveInStack = pressInStack + QPoint(18, 9);
			sendMiniWindowMouseMove(viewport, outputStack, firstMoveInStack);
			QCoreApplication::processEvents();

			const QRect firstResizeRect(startRect.topLeft(),
			                            QSize(firstMoveInStack.x() - startRect.left() + 1,
			                                  firstMoveInStack.y() - startRect.top() + 1));
			QTRY_COMPARE(window.rect, firstResizeRect);
			QCOMPARE(firstResizeRect.topLeft(), startRect.topLeft());
			QCOMPARE(firstResizeRect.width(), firstMoveInStack.x() - startRect.left() + 1);
			QCOMPARE(firstResizeRect.height(), firstMoveInStack.y() - startRect.top() + 1);
			QCOMPARE(window.lastMousePosition, firstMoveInStack - startRect.topLeft());

			const QPoint fastMoveInStack = pressInStack + QPoint(74, 33);
			sendMiniWindowMouseMove(viewport, outputStack, fastMoveInStack);
			QCoreApplication::processEvents();
			const QRect fastResizeRect(startRect.topLeft(), QSize(fastMoveInStack.x() - startRect.left() + 1,
			                                                      fastMoveInStack.y() - startRect.top() + 1));
			QTRY_COMPARE(window.rect, fastResizeRect);
			QCOMPARE(fastResizeRect.topLeft(), startRect.topLeft());
			QCOMPARE(fastResizeRect.width(), fastMoveInStack.x() - startRect.left() + 1);
			QCOMPARE(fastResizeRect.height(), fastMoveInStack.y() - startRect.top() + 1);
			QCOMPARE(window.lastMousePosition, fastMoveInStack - startRect.topLeft());
			QTRY_VERIFY(widgetRectMostlyMatchesColor(outputStack, fastResizeRect, overlayColour, 75));

			QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier,
			                    viewport->mapFrom(outputStack, fastMoveInStack));
			QCoreApplication::processEvents();
			QTRY_VERIFY(!view.isMiniWindowCaptureActive());
			resetTestState();
		}

		void nativeOutputRendererMiniWindowCapturedResizeClampsDragPointToOutputEdge()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);

			const QRect viewportInStack(viewport->mapTo(outputStack, QPoint(0, 0)), viewport->size());
			QVERIFY(viewportInStack.width() > 260);
			QVERIFY(viewportInStack.height() > 160);

			constexpr QColor overlayColour(40, 90, 210, 255);
			const QRect      startRect(viewportInStack.left() + 30, viewportInStack.bottom() - 58, 96, 54);
			QVERIFY(viewportInStack.contains(startRect.topLeft()));
			QVERIFY(viewportInStack.contains(startRect.bottomRight()));
			WorldRuntime *const runtime = runtimeForTest();
			installMiniWindowResizeCallbacks(*runtime, QStringLiteral("native-resize-clamped"),
			                                 overlayColour);

			MiniWindow &window =
			    appendTestMiniWindow(QStringLiteral("native-resize-clamped"), startRect, 0, overlayColour);
			QCOMPARE(installTestMiniWindowHotspot(
			             *runtime, window, QStringLiteral("resize"),
			             QRect(startRect.width() - 12, startRect.height() - 12, 12, 12),
			             QStringLiteral("drag_test_resize_down"), {}, {}, QStringLiteral("drag_test_resize")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint pressInStack    = QPoint(startRect.right() - 2, startRect.bottom() - 2);
			const QPoint pressInViewport = viewport->mapFrom(outputStack, pressInStack);
			QVERIFY(viewport->rect().contains(pressInViewport));
			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, pressInViewport);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isMiniWindowCaptureActive());

			const QPoint outsideMoveInStack(pressInStack.x() + 18, outputStack->height() + 32);
			QVERIFY(!outputStack->rect().contains(outsideMoveInStack));
			sendMiniWindowMouseMove(viewport, outputStack, outsideMoveInStack);
			QCoreApplication::processEvents();

			const QPoint constrainedMoveInStack(outsideMoveInStack.x(), outputStack->height() - 1);
			const QRect  resizedRect(startRect.topLeft(),
			                         QSize(constrainedMoveInStack.x() - startRect.left() + 1,
			                               constrainedMoveInStack.y() - startRect.top() + 1));
			QTRY_COMPARE(window.rect, resizedRect);
			QCOMPARE(resizedRect.topLeft(), startRect.topLeft());
			QCOMPARE(resizedRect.width(), constrainedMoveInStack.x() - startRect.left() + 1);
			QCOMPARE(resizedRect.height(), constrainedMoveInStack.y() - startRect.top() + 1);
			QCOMPARE(window.lastMousePosition, constrainedMoveInStack - startRect.topLeft());
			QCOMPARE(window.clientMousePosition, constrainedMoveInStack);

			sendMiniWindowMouseRelease(viewport, outputStack, outsideMoveInStack);
			QTRY_VERIFY(!view.isMiniWindowCaptureActive());
			resetTestState();
		}

		void nativeOutputRendererOrdinaryHotspotRetainsUnboundedCaptureCoordinates()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QVERIFY(outputStack->width() > 220);
			QVERIFY(outputStack->height() > 140);
			WorldRuntime *const runtime = runtimeForTest();
			installMiniWindowCallbackTrace(*runtime);

			const QRect startRect(40, 40, 120, 60);
			MiniWindow &window = appendTestMiniWindow(QStringLiteral("ordinary-capture"), startRect, 0,
			                                          QColor(40, 90, 210, 255));
			QCOMPARE(installTestMiniWindowHotspot(
			             *runtime, window, QStringLiteral("ordinary"), QRect(QPoint(0, 0), startRect.size()),
			             QStringLiteral("ordinary_capture_down"), QStringLiteral("ordinary_capture_cancel"),
			             QStringLiteral("ordinary_capture_up")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint pressInStack = startRect.center();
			QTest::mousePress(outputStack, Qt::LeftButton, Qt::NoModifier, pressInStack);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isMiniWindowCaptureActive());

			const QPoint outsideInStack(outputStack->width() + 30, pressInStack.y());
			sendMiniWindowMouseMove(outputStack, outputStack, outsideInStack);
			QCOMPARE(window.clientMousePosition, outsideInStack);

			sendMiniWindowMouseRelease(outputStack, outputStack, outsideInStack);
			QTRY_VERIFY(!view.isMiniWindowCaptureActive());
			QTRY_COMPARE(miniWindowCallbackTrace(*runtime).size(), 2);
			const auto trace = miniWindowCallbackTrace(*runtime);
			QCOMPARE(trace.at(0).functionName, QStringLiteral("ordinary_capture_down"));
			QCOMPARE(trace.at(1).functionName, QStringLiteral("ordinary_capture_cancel"));
			resetTestState();
		}

		void nativeOutputRendererDragReleaseOutsideUsesRawHitTestPoint()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QVERIFY(outputStack->width() > 220);
			QVERIFY(outputStack->height() > 140);
			WorldRuntime *const runtime = runtimeForTest();
			installMiniWindowCallbackTrace(*runtime);

			const QRect startRect(outputStack->width() - 120, 40, 120, 60);
			MiniWindow &window = appendTestMiniWindow(QStringLiteral("drag-release-hit-test"), startRect, 0,
			                                          QColor(40, 90, 210, 255));
			QCOMPARE(installTestMiniWindowHotspot(
			             *runtime, window, QStringLiteral("drag"), QRect(QPoint(0, 0), startRect.size()),
			             QStringLiteral("drag_release_down"), QStringLiteral("drag_release_cancel"),
			             QStringLiteral("drag_release_up"), QStringLiteral("drag_release_move"),
			             QStringLiteral("drag_release_callback")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint pressInStack(startRect.right() - 2, startRect.center().y());
			QTest::mousePress(outputStack, Qt::LeftButton, Qt::NoModifier, pressInStack);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isMiniWindowCaptureActive());

			const QPoint outsideInStack(outputStack->width() + 30, pressInStack.y());
			sendMiniWindowMouseMove(outputStack, outputStack, outsideInStack);
			QCOMPARE(view.lastMousePosition(), outsideInStack);
			QCOMPARE(window.clientMousePosition, QPoint(outputStack->width() - 1, outsideInStack.y()));
			sendMiniWindowMouseRelease(outputStack, outputStack, outsideInStack);
			QTRY_VERIFY(!view.isMiniWindowCaptureActive());
			QCOMPARE(view.lastMousePosition(), outsideInStack);
			QCOMPARE(window.clientMousePosition, QPoint(outputStack->width() - 1, outsideInStack.y()));
			QTRY_COMPARE(miniWindowCallbackTrace(*runtime).size(), 4);
			const auto trace = miniWindowCallbackTrace(*runtime);
			QCOMPARE(trace.at(0).functionName, QStringLiteral("drag_release_down"));
			QCOMPARE(trace.at(1).functionName, QStringLiteral("drag_release_move"));
			QCOMPARE(trace.at(2).functionName, QStringLiteral("drag_release_callback"));
			QCOMPARE(trace.at(3).functionName, QStringLiteral("drag_release_cancel"));
			resetTestState();
		}

		void nativeOutputRendererMiniWindowReleaseFlushesPendingResizeDrag()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QVERIFY(outputStack->width() > 260);
			QVERIFY(outputStack->height() > 160);

			constexpr QColor    overlayColour(40, 90, 210, 255);
			const QRect         startRect(40, 40, 96, 54);
			WorldRuntime *const runtime = runtimeForTest();
			installMiniWindowResizeCallbacks(*runtime, QStringLiteral("native-release-flush-resize"),
			                                 overlayColour);
			MiniWindow &window = appendTestMiniWindow(QStringLiteral("native-release-flush-resize"),
			                                          startRect, 0, overlayColour);
			QCOMPARE(installTestMiniWindowHotspot(
			             *runtime, window, QStringLiteral("resize"),
			             QRect(startRect.width() - 12, startRect.height() - 12, 12, 12),
			             QStringLiteral("drag_test_resize_down"), {}, {}, QStringLiteral("drag_test_resize"),
			             QStringLiteral("drag_test_release_after_resize")),
			         eOK);
			view.onMiniWindowsChanged();
			QCoreApplication::processEvents();

			const QPoint pressInStack = QPoint(startRect.right() - 2, startRect.bottom() - 2);
			QTest::mousePress(outputStack, Qt::LeftButton, Qt::NoModifier, pressInStack);
			QCoreApplication::processEvents();
			QTRY_VERIFY(view.isMiniWindowCaptureActive());
			QString pressPosition;
			QTRY_VERIFY(runtime->findVariable(QStringLiteral("test_miniwindow_resize_press"), pressPosition));
			QCOMPARE(pressPosition, QStringLiteral("%1:%2").arg(pressInStack.x()).arg(pressInStack.y()));

			const QPoint moveInStack = pressInStack + QPoint(64, 28);
			const QPoint moveGlobal  = outputStack->mapToGlobal(moveInStack);
			QMouseEvent  moveEvent(QEvent::MouseMove, QPointF(moveInStack), QPointF(moveInStack),
			                       QPointF(moveGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(outputStack, &moveEvent);
			QString moveResult;
			QVERIFY(!runtime->findVariable(QStringLiteral("test_miniwindow_resize_move"), moveResult));

			const QSize expectedResizeSize(moveInStack.x() - startRect.left() + 1,
			                               moveInStack.y() - startRect.top() + 1);
			QTest::mouseRelease(outputStack, Qt::LeftButton, Qt::NoModifier, moveInStack);

			QString callbackTrace;
			QTRY_VERIFY(runtime->findVariable(QStringLiteral("test_miniwindow_resize_trace"), callbackTrace));
			QCOMPARE(callbackTrace, QStringLiteral("down;move;release;"));
			QTRY_COMPARE(window.rect, QRect(startRect.topLeft(), expectedResizeSize));
			QString releaseState;
			QTRY_VERIFY(
			    runtime->findVariable(QStringLiteral("test_miniwindow_resize_release"), releaseState));
			QCOMPARE(releaseState, QStringLiteral("%1:%2:%3:%4")
			                           .arg(expectedResizeSize.width())
			                           .arg(expectedResizeSize.height())
			                           .arg(moveInStack.x())
			                           .arg(moveInStack.y()));
			QTRY_VERIFY(!view.isMiniWindowCaptureActive());
			resetTestState();
		}

		void nativeOutputRendererMiniWindowBodyWithoutHotspotDoesNotBlockTextSelection()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			runtimeOutputForTest(view).appendOutputText(
			    QStringLiteral("native-selection-pass-through-target"), true);
			QCoreApplication::processEvents();

			QSplitter *outputSplitter = findOutputSplitter(view);
			QVERIFY(outputSplitter);
			QWidget *outputStack = outputSplitter->parentWidget();
			QVERIFY(outputStack);
			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);

			const QRect viewportInStack(viewport->mapTo(outputStack, QPoint(0, 0)), viewport->size());
			QVERIFY(!viewportInStack.isEmpty());
			appendTestMiniWindow(QStringLiteral("native-pass-through-window"), viewportInStack, 0,
			                     QColor(0, 0, 0, 0));
			outputStack->update();
			QCoreApplication::processEvents();

			const QPoint dragStart(8, qBound(8, viewport->height() / 3, viewport->height() - 12));
			const QPoint dragEnd(qBound(16, dragStart.x() + 240, qMax(16, viewport->width() - 8)),
			                     dragStart.y());
			QVERIFY(viewport->rect().contains(dragStart));
			QVERIFY(viewport->rect().contains(dragEnd));

			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, dragStart);
			QTest::mouseMove(viewport, dragEnd, 5);
			QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, dragEnd);

			QTRY_VERIFY(view.hasOutputSelection());
			QTRY_VERIFY(view.outputSelectionText().contains(QStringLiteral("selection-pass-through")));
			resetTestState();
		}

		void nativeOutputSelectionDragStopsWhenMouseMoveHasNoPressedButton()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			runtimeOutputForTest(view).appendOutputText(
			    QStringLiteral("native-drag-stop-target-abcdefghijklmnopqrstuvwxyz-0123456789"), true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QWidget *viewport = browser->viewport();
			QVERIFY(viewport);
			QVERIFY(viewport->width() > 80);
			QVERIFY(viewport->height() > 24);

			const QPoint dragStart(10, qBound(10, viewport->height() / 2, viewport->height() - 10));
			const QPoint dragFar(qBound(20, viewport->width() - 10, viewport->width() - 10), dragStart.y());
			const QPoint dragNear(18, dragStart.y());
			QVERIFY(viewport->rect().contains(dragStart));
			QVERIFY(viewport->rect().contains(dragFar));
			QVERIFY(viewport->rect().contains(dragNear));

			QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, dragStart);
			QTest::mouseMove(viewport, dragFar, 5);
			QTRY_VERIFY(view.hasOutputSelection());
			const QString selectionBeforeLostMove = view.outputSelectionText();
			QVERIFY(!selectionBeforeLostMove.isEmpty());

			const QPoint globalNear = viewport->mapToGlobal(dragNear);
			QMouseEvent  lostMove(QEvent::MouseMove, QPointF(dragNear), QPointF(globalNear), Qt::NoButton,
			                      Qt::NoButton, Qt::NoModifier);
			QCoreApplication::sendEvent(viewport, &lostMove);
			QCoreApplication::processEvents();
			QCOMPARE(view.outputSelectionText(), selectionBeforeLostMove);

			const QPoint globalFar = viewport->mapToGlobal(dragFar);
			QMouseEvent  hoverMove(QEvent::MouseMove, QPointF(dragFar), QPointF(globalFar), Qt::NoButton,
			                       Qt::NoButton, Qt::NoModifier);
			QCoreApplication::sendEvent(viewport, &hoverMove);
			QCoreApplication::processEvents();
			QCOMPARE(view.outputSelectionText(), selectionBeforeLostMove);

			QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, dragFar);
			resetTestState();
		}

		void repeatedDoubleClickPromotesWordSelectionToLogicalLineInEveryOutputPane()
		{
			struct WordHit
			{
					QPoint  point{-1, -1};
					QString word;
					QString line;
			};

			auto findWordHit = [](const WorldView &view, const QTextBrowser *browser)
			{
				WordHit result;
				if (!browser || !browser->viewport())
					return result;

				const QRect viewportRect = browser->viewport()->rect();
				for (int y = viewportRect.top() + 1; y <= viewportRect.bottom(); y += 2)
				{
					for (int x = viewportRect.left() + 1; x <= viewportRect.right(); x += 2)
					{
						WorldView::NativeOutputPosition position;
						bool                            textHit = false;
						if (!view.nativeOutputHitTest(reinterpret_cast<const WrapTextBrowser *>(browser),
						                              {x, y}, position, nullptr, nullptr, true, true,
						                              &textHit) ||
						    !textHit)
						{
							continue;
						}

						WorldView::NativeOutputPosition wordStart;
						WorldView::NativeOutputPosition wordEnd;
						if (!view.nativeOutputWordRange(position, wordStart, wordEnd))
							continue;

						const WorldView::NativeOutputRenderLines &lines = view.nativeOutputRenderLines();
						if (position.line < 0 || position.line >= lines.size())
							continue;
						const QString line = lines.at(position.line).text;
						const QString word = line.mid(wordStart.column, wordEnd.column - wordStart.column);
						if (word.isEmpty() || word == line)
							continue;

						result.point = {x, y};
						result.word  = word;
						result.line  = line;
						return result;
					}
				}
				return result;
			};

			auto verifyPromotion =
			    [](WorldView &view, QTextBrowser *browser, const WordHit &hit, const bool useQpaSequence)
			{
				QVERIFY(browser);
				QVERIFY(browser->viewport());
				QVERIFY(hit.point.x() >= 0 && hit.point.y() >= 0);
				QVERIFY(!hit.word.isEmpty());
				QVERIFY(hit.line.contains(hit.word));
				QVERIFY(hit.word != hit.line);

				auto sendQpaDoubleClick = [browser, &hit]
				{
					QWindow *window = browser->window()->windowHandle();
					QVERIFY(window);
					const QPoint windowPoint =
					    window->mapFromGlobal(browser->viewport()->mapToGlobal(hit.point));
					QTest::mouseMove(window, windowPoint, QTest::mouseDoubleClickInterval + 1);
					QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, windowPoint, 10);
				};
				auto sendSingleClick = [browser, &hit, useQpaSequence]
				{
					if (useQpaSequence)
					{
						QWindow *window = browser->window()->windowHandle();
						QVERIFY(window);
						const QPoint windowPoint =
						    window->mapFromGlobal(browser->viewport()->mapToGlobal(hit.point));
						QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, windowPoint, 10);
					}
					else
					{
						QTest::mouseClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, hit.point);
						QCoreApplication::processEvents();
					}
				};
				auto expireTripleClickTracking = [&view, verifyElapsedExpiry = useQpaSequence]() mutable
				{
					if (verifyElapsedExpiry)
					{
						QTest::qWait(QTest::mouseDoubleClickInterval + 1);
						verifyElapsedExpiry = false;
						return;
					}
					view.m_nativeOutputTripleClickTimer.invalidate();
				};

				if (useQpaSequence)
				{
					sendQpaDoubleClick();
				}
				else
				{
					QTest::mouseDClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, hit.point);
					QTest::mouseRelease(browser->viewport(), Qt::LeftButton, Qt::NoModifier, hit.point);
					QCoreApplication::processEvents();
				}
				QCOMPARE(view.outputSelectionText(), hit.word);
				sendSingleClick();
				QCOMPARE(view.outputSelectionText(), hit.line);

				expireTripleClickTracking();
				if (useQpaSequence)
				{
					sendQpaDoubleClick();
				}
				else
				{
					QTest::mouseDClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, hit.point);
					QTest::mouseRelease(browser->viewport(), Qt::LeftButton, Qt::NoModifier, hit.point);
					QCoreApplication::processEvents();
				}
				QCOMPARE(view.outputSelectionText(), hit.word);
				expireTripleClickTracking();

				if (useQpaSequence)
				{
					sendQpaDoubleClick();
				}
				else
				{
					QTest::mouseClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, hit.point);
					QCoreApplication::processEvents();
					QVERIFY(!view.hasOutputSelection());

					QTest::mouseDClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, hit.point);
					QTest::mouseRelease(browser->viewport(), Qt::LeftButton, Qt::NoModifier, hit.point);
					QCoreApplication::processEvents();
				}
				QCOMPARE(view.outputSelectionText(), hit.line);
			};

			resetTestState();
			{
				WorldView view;
				setTestRuntimeObserver(view, runtimeForTest());
				view.resize(760, 460);
				view.show();
				QCoreApplication::processEvents();

				runtimeOutputForTest(view).appendOutputText(
				    QStringLiteral("mainprefix selectedword mainsuffix"), true);
				QCoreApplication::processEvents();

				QTextBrowser *browser = findVisibleOutputBrowser(view);
				QVERIFY(browser);
				const WordHit hit = findWordHit(view, browser);
				verifyPromotion(view, browser, hit, true);
			}

			resetTestState();
			{
				WorldView view;
				setTestRuntimeObserver(view, runtimeForTest());
				view.resize(760, 460);
				view.show();
				QCoreApplication::processEvents();

				for (int i = 0; i < 280; ++i)
				{
					runtimeOutputForTest(view).appendOutputText(
					    QStringLiteral("splitprefix%1 splitword%1 splitsuffix%1").arg(i), true);
				}
				QCoreApplication::processEvents();

				QCOMPARE(view.setOutputScroll(0, true), 0);
				QCoreApplication::processEvents();
				QTRY_VERIFY(view.isScrollbackSplitActive());

				const auto [splitTop, splitBottom] = findSplitOutputBrowsers(view);
				QVERIFY(splitTop);
				QVERIFY(splitBottom);

				const WordHit topHit = findWordHit(view, splitTop);
				verifyPromotion(view, splitTop, topHit, false);

				const WordHit bottomHit = findWordHit(view, splitBottom);
				verifyPromotion(view, splitBottom, bottomHit, false);
			}
			resetTestState();
		}

		void doubleClickOnHyperlinkSelectsWithoutActivatingAndSingleClickStillActivates()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			const QString           linkedText = QStringLiteral("linkedword");
			const QString           suffix     = QStringLiteral(" trailing text");
			const QString           line       = linkedText + suffix;
			WorldRuntime::StyleSpan linkSpan;
			linkSpan.length     = boundedSizeToInt(linkedText.size());
			linkSpan.actionType = WorldRuntime::ActionSend;
			linkSpan.action     = QStringLiteral("examine linkedword");
			WorldRuntime::StyleSpan suffixSpan;
			suffixSpan.length = boundedSizeToInt(suffix.size());
			runtimeOutputForTest(view).appendOutputTextStyled(line, {linkSpan, suffixSpan}, true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->viewport());

			QPoint      anchorPoint{-1, -1};
			const QRect viewportRect = browser->viewport()->rect();
			for (int y = viewportRect.top() + 1; y <= viewportRect.bottom() && anchorPoint.x() < 0; y += 2)
			{
				for (int x = viewportRect.left() + 1; x <= viewportRect.right(); x += 2)
				{
					WorldView::NativeOutputPosition position;
					QString                         href;
					if (view.nativeOutputHitTest(reinterpret_cast<const WrapTextBrowser *>(browser), {x, y},
					                             position, &href, nullptr, true, true) &&
					    QUrl::fromPercentEncoding(href.toUtf8()) == linkSpan.action)
					{
						anchorPoint = {x, y};
						break;
					}
				}
			}
			QVERIFY(anchorPoint.x() >= 0 && anchorPoint.y() >= 0);

			QWindow *window = browser->window()->windowHandle();
			QVERIFY(window);
			const QPoint windowPoint = window->mapFromGlobal(browser->viewport()->mapToGlobal(anchorPoint));
			auto         sendDoubleClick = [window, windowPoint]
			{
				QTest::mouseMove(window, windowPoint, QTest::mouseDoubleClickInterval + 1);
				QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, windowPoint, 10);
			};

			QSignalSpy activatedSpy(&view, &WorldView::hyperlinkActivated);
			sendDoubleClick();
			QCOMPARE(view.outputSelectionText(), linkedText);
			QCOMPARE(activatedSpy.count(), 0);

			QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, windowPoint, 10);
			QCOMPARE(view.outputSelectionText(), line);
			QCOMPARE(activatedSpy.count(), 0);

			QStyleHints *styleHints = QGuiApplication::styleHints();
			QVERIFY(styleHints);
			const int doubleClickInterval = qMax(0, styleHints->mouseDoubleClickInterval());
			QTest::qWait(doubleClickInterval + 20);
			QCOMPARE(activatedSpy.count(), 0);

			QTest::mouseMove(window, windowPoint, QTest::mouseDoubleClickInterval + 1);
			QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, windowPoint, 10);
			QCOMPARE(activatedSpy.count(), 0);
			QTRY_COMPARE_WITH_TIMEOUT(activatedSpy.count(), 1, doubleClickInterval + 1000);
			QCOMPARE(QUrl::fromPercentEncoding(activatedSpy.at(0).at(0).toString().toUtf8()),
			         linkSpan.action);

			resetTestState();
		}

		void doubleClickAcrossAdjacentHyperlinksDoesNotActivateEitherLink()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			const QString           linkedText = QStringLiteral("ab");
			const QString           suffix     = QStringLiteral(" trailing text");
			WorldRuntime::StyleSpan firstLinkSpan;
			firstLinkSpan.length     = 1;
			firstLinkSpan.actionType = WorldRuntime::ActionSend;
			firstLinkSpan.action     = QStringLiteral("first adjacent action");
			WorldRuntime::StyleSpan secondLinkSpan;
			secondLinkSpan.length     = 1;
			secondLinkSpan.actionType = WorldRuntime::ActionSend;
			secondLinkSpan.action     = QStringLiteral("second adjacent action");
			WorldRuntime::StyleSpan suffixSpan;
			suffixSpan.length = boundedSizeToInt(suffix.size());
			runtimeOutputForTest(view).appendOutputTextStyled(
			    linkedText + suffix, {firstLinkSpan, secondLinkSpan, suffixSpan}, true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->viewport());
			QStyleHints *styleHints = QGuiApplication::styleHints();
			QVERIFY(styleHints);
			const int maximumDoubleClickDistance = styleHints->mouseDoubleClickDistance();
			QVERIFY(maximumDoubleClickDistance > 0);

			QPoint      firstPoint{-1, -1};
			QPoint      secondPoint{-1, -1};
			int         closestDistance = std::numeric_limits<int>::max();
			const QRect viewportRect    = browser->viewport()->rect();
			const int   probeRight      = qMin(viewportRect.right(), viewportRect.left() + 200);
			for (int y = viewportRect.top(); y <= viewportRect.bottom(); ++y)
			{
				QPoint rightmostFirstPoint{-1, -1};
				for (int x = viewportRect.left(); x <= probeRight; ++x)
				{
					WorldView::NativeOutputPosition position;
					QString                         href;
					if (!view.nativeOutputHitTest(reinterpret_cast<const WrapTextBrowser *>(browser), {x, y},
					                              position, &href, nullptr, true, false))
					{
						continue;
					}
					const QString action = QUrl::fromPercentEncoding(href.toUtf8());
					if (action == firstLinkSpan.action)
					{
						rightmostFirstPoint = {x, y};
						continue;
					}
					if (action != secondLinkSpan.action || rightmostFirstPoint.x() < 0)
						continue;

					const int distance = x - rightmostFirstPoint.x();
					if (distance < closestDistance)
					{
						closestDistance = distance;
						firstPoint      = rightmostFirstPoint;
						secondPoint     = {x, y};
					}
					break;
				}
			}
			QVERIFY(firstPoint.x() >= 0 && firstPoint.y() >= 0);
			QVERIFY(secondPoint.x() >= 0 && secondPoint.y() >= 0);
			QVERIFY(closestDistance <= maximumDoubleClickDistance);

			QWindow *window = browser->window()->windowHandle();
			QVERIFY(window);
			const QPoint firstWindowPoint =
			    window->mapFromGlobal(browser->viewport()->mapToGlobal(firstPoint));
			const QPoint secondWindowPoint =
			    window->mapFromGlobal(browser->viewport()->mapToGlobal(secondPoint));

			QSignalSpy activatedSpy(&view, &WorldView::hyperlinkActivated);
			QTest::mouseMove(window, firstWindowPoint, QTest::mouseDoubleClickInterval + 1);
			QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, firstWindowPoint, 10);
			QCOMPARE(activatedSpy.count(), 0);
			QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, secondWindowPoint, 10);
			QCOMPARE(view.outputSelectionText(), linkedText);
			QCOMPARE(activatedSpy.count(), 0);

			QVERIFY(!view.m_hyperlinkActivationTimer->isActive());
			QVERIFY(view.m_pendingHyperlinkActivationHref.isEmpty());
			QCOMPARE(activatedSpy.count(), 0);

			resetTestState();
		}

		void failedDoubleClickHitStopsDraggingAndCancelsPendingHyperlinkActivation()
		{
			resetTestState();

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(760, 460);
			view.show();
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QVERIFY(browser->viewport());
			QVERIFY(view.nativeOutputRenderLines().isEmpty());

			view.m_nativeOutputSelection.dragging   = true;
			view.m_nativeOutputSelection.sourceView = reinterpret_cast<WrapTextBrowser *>(browser);
			view.scheduleHyperlinkActivation(QStringLiteral("pending action"));
			QVERIFY(view.m_hyperlinkActivationTimer->isActive());

			const QPoint localPoint  = browser->viewport()->rect().center();
			const QPoint globalPoint = browser->viewport()->mapToGlobal(localPoint);
			QMouseEvent  doubleClick(QEvent::MouseButtonDblClick, QPointF(localPoint), QPointF(globalPoint),
			                         Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QVERIFY(!view.handleNativeOutputMouseEvent(&doubleClick, browser->viewport()));
			QVERIFY(!view.m_nativeOutputSelection.dragging);
			QVERIFY(view.m_pendingHyperlinkActivationHref.isEmpty());
			QVERIFY(!view.m_hyperlinkActivationTimer->isActive());

			resetTestState();
		}

		void mxpContextMenuActionParsingBuildsRightClickEntries()
		{
			const QVector<QPair<QString, QString>> actions = WorldView::parseMxpContextMenuActions(
			    QStringLiteral("examine assistant|consider assistant|attack assistant"),
			    QStringLiteral(
			        "Right mouse click to act|Examine assistant|Consider assistant|Attack assistant"));
			QCOMPARE(actions.size(), 3);
			QCOMPARE(actions.at(0).first, QStringLiteral("examine assistant"));
			QCOMPARE(actions.at(0).second, QStringLiteral("Examine assistant"));
			QCOMPARE(actions.at(1).first, QStringLiteral("consider assistant"));
			QCOMPARE(actions.at(1).second, QStringLiteral("Consider assistant"));
			QCOMPARE(actions.at(2).first, QStringLiteral("attack assistant"));
			QCOMPARE(actions.at(2).second, QStringLiteral("Attack assistant"));

			const QVector<QPair<QString, QString>> apostropheActions = WorldView::parseMxpContextMenuActions(
			    QStringLiteral("examine a scroll of 'harm'|consider a scroll of 'harm'"),
			    QStringLiteral(
			        "Right mouse click to act|Examine a scroll of 'harm'|Consider a scroll of 'harm'"));
			QCOMPARE(apostropheActions.size(), 2);
			QCOMPARE(apostropheActions.at(0).first, QStringLiteral("examine a scroll of 'harm'"));
			QCOMPARE(apostropheActions.at(0).second, QStringLiteral("Examine a scroll of 'harm'"));
			QCOMPARE(apostropheActions.at(1).first, QStringLiteral("consider a scroll of 'harm'"));
			QCOMPARE(apostropheActions.at(1).second, QStringLiteral("Consider a scroll of 'harm'"));
		}

		void runtimeSettingsRebuildAttributeKeysExcludeWrapAndHyperlinkPresentation()
		{
			const QSet<QString> &rebuildKeys = WorldView::runtimeSettingsRebuildAttributeKeys();
			QVERIFY(!rebuildKeys.contains(QStringLiteral("wrap")));
			QVERIFY(!rebuildKeys.contains(QStringLiteral("wrap_column")));
			QVERIFY(!rebuildKeys.contains(QStringLiteral("auto_wrap_window_width")));
			QVERIFY(!rebuildKeys.contains(QStringLiteral("naws")));
			QVERIFY(!rebuildKeys.contains(QStringLiteral("use_custom_link_colour")));
			QVERIFY(!rebuildKeys.contains(QStringLiteral("underline_hyperlinks")));
			QVERIFY(!rebuildKeys.contains(QStringLiteral("hyperlink_colour")));
			QVERIFY(rebuildKeys.contains(QStringLiteral("show_bold")));
			QVERIFY(rebuildKeys.contains(QStringLiteral("line_spacing")));
		}

		void applyRuntimeSettingsWithoutOutputRebuildPreservesRuntimeBuffer()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("output_font_height"), QStringLiteral("10"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("existing-buffer-line"), true);
			QVERIFY(view.outputLines().contains(QStringLiteral("existing-buffer-line")));

			view.applyRuntimeSettingsWithoutOutputRebuild();
			QVERIFY(view.outputLines().contains(QStringLiteral("existing-buffer-line")));

			setTestWorldAttribute(QStringLiteral("output_font_height"), QStringLiteral("11"));
			view.applyRuntimeSettings();
			QVERIFY(view.outputLines().contains(QStringLiteral("existing-buffer-line")));

			resetTestState();
		}

		void restoreOutputFromPersistedLinesPopulatesCompleteBuffer()
		{
			resetTestState();

			WorldView view;
			view.resize(860, 520);
			view.show();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> lines;
			lines.reserve(400);
			for (int i = 0; i < 400; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("lazy-%1").arg(i, 3, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				lines.push_back(entry);
			}

			view.restoreOutputFromPersistedLines(lines);
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("lazy-399")));
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("lazy-000")));

			resetTestState();
		}

		/**
		 * @brief Verifies full rebuilds share one-source text while retaining copy-on-write isolation.
		 */
		void nativeFullRebuildSharesSingleSourceTextAndPreservesCopyOnWrite()
		{
			resetTestState();
			const ScopedTestStateReset resetState;

			WorldRuntime *const        runtime = runtimeForTest();
			WorldView                  view;
			setTestRuntimeObserver(view, runtime);

			WorldRuntime::LineEntry entry;
			entry.text       = QString(256, QLatin1Char('s')) + QStringLiteral("-shared-source");
			entry.flags      = WorldRuntime::LineOutput;
			entry.hardReturn = true;
			entry.lineNumber = 1;
			runtime->replaceOutputLines({entry});

			const WorldView::NativeOutputRenderLines &renderLines = view.nativeOutputRenderLines();
			QCOMPARE(sizeToInt(renderLines.size()), 1);
			QCOMPARE(renderLines.constFirst().text, entry.text);
			QVERIFY(renderLines.constFirst().text.constData() ==
			        runtime->lines().constFirst().text.constData());

			entry.text[0] = QLatin1Char('m');
			QCOMPARE(renderLines.constFirst().text.at(0), QLatin1Char('s'));
		}

		void applyRuntimeSettingsRebuildPreservesEndAnchorForRestoredBuffer()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("use_default_output_font"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("output_font_name"), QStringLiteral("Monospace"));
			setTestWorldAttribute(QStringLiteral("output_font_height"), QStringLiteral("10"));
			setTestWorldAttribute(QStringLiteral("output_font_weight"), QStringLiteral("400"));
			setTestWorldAttribute(QStringLiteral("output_font_charset"), QStringLiteral("1"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(860, 520);
			view.show();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> lines;
			lines.reserve(3200);
			for (int i = 0; i < 3200; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("anchor-%1").arg(i, 4, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				lines.push_back(entry);
			}
			runtimeForTest()->replaceOutputLines(lines);
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("anchor-0000")));

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);
			bar->setValue(bar->maximum());
			QCoreApplication::processEvents();
			{
				const int endTolerance = qMax(1, bar->pageStep());
				QVERIFY(bar->value() >= (bar->maximum() - endTolerance));
			}

			setTestWorldAttribute(QStringLiteral("output_font_height"), QStringLiteral("18"));
			view.applyRuntimeSettings();

			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("anchor-0000")));
			QTRY_VERIFY2(
			    [&]
			    {
				    QScrollBar *scrollBar = browser->verticalScrollBar();
				    if (!scrollBar)
					    return false;
				    const int endTolerance = qMax(1, scrollBar->pageStep());
				    return scrollBar->value() >= (scrollBar->maximum() - endTolerance);
			    }(),
			    "Output viewport drifted away from end after runtime-settings rebuild.");

			resetTestState();
		}

		void resizeEventPreservesEndAnchorWhenViewportWasAtEnd()
		{
			resetTestState();

			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("1"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(1080, 520);
			view.show();
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 320; ++i)
			{
				const QString line = QStringLiteral("resize-anchor-%1 ").arg(i, 4, 10, QLatin1Char('0')) +
				                     QString(220, QLatin1Char('x'));
				runtimeOutputForTest(view).appendOutputText(line, true);
			}
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *bar = browser->verticalScrollBar();
			QVERIFY(bar);

			bar->setValue(bar->maximum());
			QCoreApplication::processEvents();

			view.resize(460, 520);

			QTRY_VERIFY2(
			    [&]
			    {
				    QScrollBar *scrollBar = browser->verticalScrollBar();
				    if (!scrollBar)
					    return false;
				    const int endTolerance = qMax(1, scrollBar->pageStep());
				    return scrollBar->value() >= (scrollBar->maximum() - endTolerance);
			    }(),
			    "Output viewport drifted away from end after world-view resize.");

			resetTestState();
		}

		void rebuildAfterRestoreReplacesBufferAtomically()
		{
			resetTestState();

			WorldView view;
			view.resize(860, 520);
			view.show();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> lazyLines;
			lazyLines.reserve(3000);
			for (int i = 0; i < 3000; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("lazy-queue-%1").arg(i, 4, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				lazyLines.push_back(entry);
			}

			view.restoreOutputFromPersistedLines(lazyLines);
			QVector<WorldRuntime::LineEntry> queuedLines;
			queuedLines.reserve(2);
			WorldRuntime::LineEntry queuedEntryA;
			queuedEntryA.text       = QStringLiteral("queued-rebuild-a");
			queuedEntryA.flags      = WorldRuntime::LineOutput;
			queuedEntryA.hardReturn = true;
			queuedLines.push_back(queuedEntryA);
			WorldRuntime::LineEntry queuedEntryB;
			queuedEntryB.text       = QStringLiteral("queued-rebuild-b");
			queuedEntryB.flags      = WorldRuntime::LineOutput;
			queuedEntryB.hardReturn = true;
			queuedLines.push_back(queuedEntryB);

			view.rebuildOutputFromLines(queuedLines);
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("queued-rebuild-a")));
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("queued-rebuild-b")));
			QVERIFY(!view.outputLines().contains(QStringLiteral("lazy-queue-2999")));
			QVERIFY(!view.outputLines().contains(QStringLiteral("lazy-queue-0000")));

			resetTestState();
		}

		void nativeRestoreLatestPayloadAppliesAtomically()
		{
			resetTestState();

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> lazyLines;
			lazyLines.reserve(9000);
			for (int i = 0; i < 9000; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("native-backfill-%1").arg(i, 5, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				lazyLines.push_back(entry);
			}
			view.restoreOutputFromPersistedLines(lazyLines);

			QVector<WorldRuntime::LineEntry> queuedRestoreLines;
			queuedRestoreLines.reserve(6000);
			for (int i = 0; i < 6000; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("native-queued-restore-%1").arg(i, 5, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				queuedRestoreLines.push_back(entry);
			}
			view.restoreOutputFromPersistedLines(queuedRestoreLines);

			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("native-queued-restore-05999")));
			QVERIFY(view.outputLines().contains(QStringLiteral("native-queued-restore-00000")));
			QVERIFY(!view.outputLines().contains(QStringLiteral("native-backfill-08999")));
			resetTestState();
		}

		void nativeRestoreSequentialCallsUseLatestPayload()
		{
			resetTestState();

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> firstRestoreLines;
			firstRestoreLines.reserve(24000);
			for (int i = 0; i < 24000; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("native-inflight-a-%1").arg(i, 5, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				firstRestoreLines.push_back(entry);
			}

			QVector<WorldRuntime::LineEntry> secondRestoreLines;
			for (int i = 0; i < 3; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("native-inflight-b-%1").arg(i);
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				secondRestoreLines.push_back(entry);
			}

			view.restoreOutputFromPersistedLines(firstRestoreLines);
			view.restoreOutputFromPersistedLines(secondRestoreLines);

			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("native-inflight-b-2")));
			QVERIFY(!view.outputLines().contains(QStringLiteral("native-inflight-a-23999")));
			resetTestState();
		}

		void nativeRestoreAppendRemainsAfterLargeRestore()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(22000);
			for (int i = 0; i < 22000; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text  = QStringLiteral("native-inflight-restore-%1").arg(i, 5, 10, QLatin1Char('0'));
				entry.flags = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				entry.lineNumber = i + 1;
				restoredLines.push_back(entry);
			}
			runtimeForTest()->replaceOutputLines(restoredLines);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("native-live-tail-line"), true);

			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("native-live-tail-line")));
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("native-inflight-restore-21999")));
			resetTestState();
		}

		void nativeRestoreStyleChangeKeepsLatestSnapshot()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("output_text_colour"), QStringLiteral("#ff0000"));

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(32000);
			for (int i = 0; i < 32000; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("native-epoch-%1").arg(i, 5, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				entry.lineNumber = i + 1;
				restoredLines.push_back(entry);
			}
			runtimeForTest()->replaceOutputLines(restoredLines);
			setTestWorldAttribute(QStringLiteral("output_text_colour"), QStringLiteral("#00ff00"));
			view.applyRuntimeSettingsWithoutOutputRebuild();

			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("native-epoch-31999")));
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("native-epoch-00000")));
			resetTestState();
		}

		void restoreReplacementDoesNotRetainPreviousBuffer()
		{
			resetTestState();

			WorldView view;
			view.resize(860, 520);
			view.show();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> initialRestoreLines;
			initialRestoreLines.reserve(3000);
			for (int i = 0; i < 3000; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("initial-restore-%1").arg(i, 4, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				initialRestoreLines.push_back(entry);
			}

			view.restoreOutputFromPersistedLines(initialRestoreLines);

			QVector<WorldRuntime::LineEntry> queuedRebuildLines;
			queuedRebuildLines.reserve(2);
			WorldRuntime::LineEntry queuedEntryA;
			queuedEntryA.text       = QStringLiteral("queued-lazy-a");
			queuedEntryA.flags      = WorldRuntime::LineOutput;
			queuedEntryA.hardReturn = true;
			queuedRebuildLines.push_back(queuedEntryA);
			WorldRuntime::LineEntry queuedEntryB;
			queuedEntryB.text       = QStringLiteral("queued-lazy-b");
			queuedEntryB.flags      = WorldRuntime::LineOutput;
			queuedEntryB.hardReturn = true;
			queuedRebuildLines.push_back(queuedEntryB);

			view.restoreOutputFromPersistedLines(queuedRebuildLines);
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("queued-lazy-a")));
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("queued-lazy-b")));
			QVERIFY(!view.outputLines().contains(QStringLiteral("initial-restore-2999")));
			QVERIFY(!view.outputLines().contains(QStringLiteral("initial-restore-0000")));

			resetTestState();
		}

		void restorePathAppliesPersistedOutputAndHistoryTogether()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(2600);
			for (int i = 0; i < 2600; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("restore-combo-%1").arg(i, 4, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				restoredLines.push_back(entry);
			}

			view.restoreOutputFromPersistedLines(restoredLines);

			const QStringList restoredHistory{
			    QStringLiteral("north"),
			    QStringLiteral("east"),
			    QStringLiteral("south"),
			};
			view.setCommandHistoryList(restoredHistory);
			QCOMPARE(view.commandHistoryList(), restoredHistory);

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			QCoreApplication::processEvents();

			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("south"));
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("east"));

			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("restore-combo-0000")));
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("restore-combo-2599")));
			QCOMPARE(view.commandHistoryList(), restoredHistory);

			resetTestState();
		}

		void outputRestoreDoesNotClearExistingCommandHistory()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			view.addToHistoryForced(QStringLiteral("look"));
			view.addToHistoryForced(QStringLiteral("north"));
			const QStringList                historyBefore = view.commandHistoryList();

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(900);
			for (int i = 0; i < 900; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("output-only-%1").arg(i, 4, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				restoredLines.push_back(entry);
			}

			view.restoreOutputFromPersistedLines(restoredLines);
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("output-only-0000")));
			QCOMPARE(view.commandHistoryList(), historyBefore);

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			QCoreApplication::processEvents();
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("north"));

			resetTestState();
		}

		void historyRestoreDoesNotMutateOutputBuffer()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("arrows_change_history"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("history_lines"), QStringLiteral("50"));

			WorldView view;
			view.resize(760, 460);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();

			runtimeOutputForTest(view).appendOutputText(QStringLiteral("history-only-output-a"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("history-only-output-b"), true);
			runtimeOutputForTest(view).appendOutputText(QStringLiteral("history-only-output-c"), true);
			QCoreApplication::processEvents();

			const QStringList outputBefore = view.outputLines();

			const QStringList restoredHistory{
			    QStringLiteral("cast heal"),
			    QStringLiteral("drink potion"),
			};
			view.setCommandHistoryList(restoredHistory);
			QCOMPARE(view.commandHistoryList(), restoredHistory);
			QCOMPARE(view.outputLines(), outputBefore);

			QPlainTextEdit *input = view.inputEditor();
			QVERIFY(input);
			input->setFocus();
			QCoreApplication::processEvents();
			QTest::keyClick(input, Qt::Key_Up);
			QCOMPARE(view.inputText(), QStringLiteral("drink potion"));

			resetTestState();
		}

		void nativeRestoreFromPersistedLinesRendersWithoutDocumentFallback()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));

			WorldView view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			auto *nativeCanvas = view.findChild<QWidget *>(QStringLiteral("worldOutputNativeCanvas"));
			QVERIFY(nativeCanvas);

			QVector<WorldRuntime::LineEntry> restoredLines;
			restoredLines.reserve(1800);
			for (int i = 0; i < 1800; ++i)
			{
				WorldRuntime::LineEntry entry;
				entry.text       = QStringLiteral("persist-native-%1").arg(i, 4, 10, QLatin1Char('0'));
				entry.flags      = WorldRuntime::LineOutput;
				entry.hardReturn = true;
				restoredLines.push_back(entry);
			}
			runtimeForTest()->replaceOutputLines(restoredLines);
			nativeCanvas->update();
			QCoreApplication::processEvents();

			QTRY_COMPARE(nativeCanvas->property("qmud_native_plain_line_count").toInt(),
			             restoredLines.size());
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("persist-native-0000")));
			QTRY_VERIFY(view.outputLines().contains(QStringLiteral("persist-native-1799")));
			resetTestState();
		}

		void nativeRestoreFromPersistedLinesPreservesHyperlinkAnchors()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("display_my_input"), QStringLiteral("0"));

			WorldRuntime::LineEntry line;
			line.text       = QStringLiteral("assistant");
			line.flags      = WorldRuntime::LineOutput;
			line.hardReturn = true;
			line.lineNumber = 1;
			WorldRuntime::StyleSpan span;
			span.length     = boundedSizeToInt(line.text.size());
			span.actionType = WorldRuntime::ActionSend;
			span.action     = QStringLiteral("examine assistant");
			span.hint       = QStringLiteral("Examine assistant");
			line.spans.push_back(span);

			QVector<WorldRuntime::LineEntry> restoredLines{line};
			WorldView                        view;
			view.resize(860, 520);
			view.show();
			setTestRuntimeObserver(view, runtimeForTest());
			view.applyRuntimeSettings();
			runtimeForTest()->replaceOutputLines(restoredLines);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			const QPoint anchorPoint = findHyperlinkPoint(view, *browser, span.action);
			QVERIFY2(anchorPoint.x() >= 0 && anchorPoint.y() >= 0,
			         "Expected preserved hyperlink hit target after native restore.");

			QSignalSpy activatedSpy(&view, &WorldView::hyperlinkActivated);
			QTest::mouseClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, anchorPoint);
			QVERIFY(view.m_hyperlinkActivationTimer->isActive());
			view.dispatchPendingHyperlinkActivation();
			QCOMPARE(activatedSpy.count(), 1);
			QCOMPARE(QUrl::fromPercentEncoding(activatedSpy.at(0).at(0).toString().toUtf8()), span.action);
			resetTestState();
		}

		void nativeWrappedHyperlinkSurvivesCappedIncrementalRestitch()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("max_output_lines"), QStringLiteral("35"));
			setTestWorldAttribute(QStringLiteral("wrap"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("auto_wrap_window_width"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("wrap_column"), QStringLiteral("28"));
			setTestWorldAttribute(QStringLiteral("indent_paras"), QStringLiteral("0"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(720, 420);
			view.show();
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			for (int i = 0; i < 35; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("wrapped-link-primer-%1").arg(i),
				                                            true);

			const QString           prefix = QStringLiteral("before words ");
			const QString           linked = QStringLiteral("click-target");
			const QString           suffix = QStringLiteral(" after words wrap here");
			const QString           text   = prefix + linked + suffix;
			WorldRuntime::StyleSpan prefixSpan;
			prefixSpan.length = boundedSizeToInt(prefix.size());
			WorldRuntime::StyleSpan linkSpan;
			linkSpan.length     = boundedSizeToInt(linked.size());
			linkSpan.actionType = WorldRuntime::ActionHyperlink;
			linkSpan.action     = QStringLiteral("https://example.org/restitch-link");
			WorldRuntime::StyleSpan suffixSpan;
			suffixSpan.length = boundedSizeToInt(suffix.size());
			appendRuntimeOutputText(view, text, {prefixSpan, linkSpan, suffixSpan}, false, true);

			for (int i = 0; i < 4; ++i)
				runtimeOutputForTest(view).appendOutputText(QStringLiteral("wrapped-link-tail-%1").arg(i),
				                                            true);
			QCoreApplication::processEvents();

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *scrollBar = browser->verticalScrollBar();
			QVERIFY(scrollBar);
			scrollBar->setValue(scrollBar->maximum());
			QCoreApplication::processEvents();

			const QPoint anchorPoint = findHyperlinkPoint(view, *browser, linkSpan.action);
			QVERIFY2(anchorPoint.x() >= 0 && anchorPoint.y() >= 0,
			         "Expected wrapped hyperlink hit target after capped incremental restitch.");

			QSignalSpy activatedSpy(&view, &WorldView::hyperlinkActivated);
			QTest::mouseClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, anchorPoint);
			QVERIFY(view.m_hyperlinkActivationTimer->isActive());
			view.dispatchPendingHyperlinkActivation();
			QCOMPARE(activatedSpy.count(), 1);
			QCOMPARE(QUrl::fromPercentEncoding(activatedSpy.at(0).at(0).toString().toUtf8()),
			         linkSpan.action);
			resetTestState();
		}

		void hyperlinkPresentationSettingsRestyleInPlaceWithoutRebuild()
		{
			resetTestState();
			setTestWorldAttribute(QStringLiteral("use_custom_link_colour"), QStringLiteral("0"));
			setTestWorldAttribute(QStringLiteral("underline_hyperlinks"), QStringLiteral("0"));

			WorldView view;
			setTestRuntimeObserver(view, runtimeForTest());
			view.resize(860, 520);
			view.show();
			view.applyRuntimeSettings();
			QCoreApplication::processEvents();

			const QColor  targetColour(QStringLiteral("#12ab34"));
			const QString oldestHref = QStringLiteral("https://example.org/inplace/000");
			QString       newestHref;
			for (int i = 0; i < 160; ++i)
			{
				const QString lineText = QStringLiteral("link-%1").arg(i, 3, 10, QLatin1Char('0'));
				const QString href =
				    QStringLiteral("https://example.org/inplace/%1").arg(i, 3, 10, QLatin1Char('0'));
				newestHref = href;
				WorldRuntime::StyleSpan span;
				span.length     = boundedSizeToInt(lineText.size());
				span.actionType = WorldRuntime::ActionHyperlink;
				span.action     = href;
				runtimeOutputForTest(view).appendOutputTextStyled(lineText, {span}, true);
			}
			QCoreApplication::processEvents();

			const QStringList linesBefore = view.outputLines();
			QVERIFY(linesBefore.contains(QStringLiteral("link-000")));
			QVERIFY(linesBefore.contains(QStringLiteral("link-159")));

			QTextBrowser *browser = findVisibleOutputBrowser(view);
			QVERIFY(browser);
			QScrollBar *scrollBar = browser->verticalScrollBar();
			QVERIFY(scrollBar);
			scrollBar->setValue(scrollBar->maximum());
			QCoreApplication::processEvents();
			const QPoint newestPointBefore = findHyperlinkPoint(view, *browser, newestHref);
			QVERIFY(newestPointBefore.x() >= 0 && newestPointBefore.y() >= 0);

			setTestWorldAttribute(QStringLiteral("use_custom_link_colour"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("underline_hyperlinks"), QStringLiteral("1"));
			setTestWorldAttribute(QStringLiteral("hyperlink_colour"), targetColour.name());
			view.applyRuntimeSettingsWithoutOutputRebuild();

			const QStringList linesAfter = view.outputLines();
			QCOMPARE(linesAfter, linesBefore);
			scrollBar->setValue(scrollBar->maximum());
			QCoreApplication::processEvents();
			const QPoint newestPointAfter = findHyperlinkPoint(view, *browser, newestHref);
			QVERIFY(newestPointAfter.x() >= 0 && newestPointAfter.y() >= 0);

			QSignalSpy activatedSpy(&view, &WorldView::hyperlinkActivated);
			QTest::mouseClick(browser->viewport(), Qt::LeftButton, Qt::NoModifier, newestPointAfter);
			QVERIFY(view.m_hyperlinkActivationTimer->isActive());
			view.dispatchPendingHyperlinkActivation();
			QCOMPARE(activatedSpy.count(), 1);
			QCOMPARE(QUrl::fromPercentEncoding(activatedSpy.at(0).at(0).toString().toUtf8()), newestHref);

			resetTestState();
		}

		// NOLINTEND(readability-convert-member-functions-to-static)
};
QTEST_MAIN(tst_WorldView_Basic)

#include "tst_WorldView_Basic.moc"

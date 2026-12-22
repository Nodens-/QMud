/*
 * QMud Project
 * Copyright (c) 2026 Panagiotis Kalogiratos (Nodens)
 *
 * File: tst_MacBundlePayloadSync.cpp
 * Role: Unit coverage for macOS bundle payload layout staging and runtime synchronization.
 */

#include "AppController.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QMap>
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest/QtTest>

namespace
{
	class tst_MacBundlePayloadSync final : public QObject
	{
			Q_OBJECT

		private slots:
			static void syncsNewStyleBundlePayloadAndStagedLuaModules();
			static void syncsLegacyContentsMacOsBundleEquivalently();
			static void preservesExistingPrefsWorldAndDatabaseFiles();
			static void skipsQmudDefaultsWhenLegacyMushclientFilesExist();
	};

	bool writeFileBytes(const QString &path, const QByteArray &data, const QDateTime &mtime = QDateTime())
	{
		if (!QDir().mkpath(QFileInfo(path).path()))
			return false;
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		if (file.write(data) != data.size() || !file.flush())
			return false;
		if (mtime.isValid() && !file.setFileTime(mtime, QFileDevice::FileModificationTime))
			return false;
		file.close();
		return true;
	}

	QByteArray readFileBytes(const QString &path)
	{
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly))
			return {};
		return file.readAll();
	}

	QMap<QString, QByteArray> collectFileTree(const QString &rootPath)
	{
		QMap<QString, QByteArray> out;
		const QDir                root(rootPath);
		QDirIterator              it(rootPath, QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			const QString absPath = it.next();
			out.insert(root.relativeFilePath(absPath), readFileBytes(absPath));
		}
		return out;
	}

	void tst_MacBundlePayloadSync::syncsNewStyleBundlePayloadAndStagedLuaModules()
	{
		// Test for the CI pipeline scripts to make sure they properly stage the bundle files.
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());

		const QString bundleRoot = QDir(tempDir.path()).filePath(QStringLiteral("QMud.app/Contents"));
		const QString appDir     = QDir(bundleRoot).filePath(QStringLiteral("MacOS"));
		const QString resPayload = QDir(bundleRoot).filePath(QStringLiteral("Resources/payload"));
		const QString pluginsLua = QDir(bundleRoot).filePath(QStringLiteral("PlugIns/lua"));
		const QString startupDir = QDir(tempDir.path()).filePath(QStringLiteral("startup"));

		QVERIFY(
		    writeFileBytes(QDir(appDir).filePath(QStringLiteral("QMud")), QByteArrayLiteral("macho-exe")));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("QMud.sqlite")),
		                       QByteArrayLiteral("bundle-prefs-db")));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("QMud.conf")),
		                       QByteArrayLiteral("bundle-conf")));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("worlds/sample.qdl")),
		                       QByteArrayLiteral("<world/>")));

#ifdef Q_OS_UNIX
		const QString fakeBuildDir = QDir(tempDir.path()).filePath(QStringLiteral("build"));
		QVERIFY(writeFileBytes(QDir(fakeBuildDir).filePath(QStringLiteral("lua/re.lua")),
		                       QByteArrayLiteral("-- re")));
		QVERIFY(writeFileBytes(QDir(fakeBuildDir).filePath(QStringLiteral("lua/json/util.lua")),
		                       QByteArrayLiteral("-- json util")));
		QVERIFY(writeFileBytes(QDir(fakeBuildDir).filePath(QStringLiteral("lua/lpeg.so")),
		                       QByteArrayLiteral("lpeg-macho")));
		QVERIFY(writeFileBytes(QDir(fakeBuildDir).filePath(QStringLiteral("socket/http.lua")),
		                       QByteArrayLiteral("-- socket http")));
		QVERIFY(writeFileBytes(QDir(fakeBuildDir).filePath(QStringLiteral("socket/core.so")),
		                       QByteArrayLiteral("socket-macho")));
		QVERIFY(writeFileBytes(QDir(fakeBuildDir).filePath(QStringLiteral("mime/core.so")),
		                       QByteArrayLiteral("mime-macho")));

		const QString stageScript = QDir(QStringLiteral(QMUD_TEST_SOURCE_DIR))
		                                .filePath(QStringLiteral("tools/scripts/mac_stage_lua_modules.sh"));
		QVERIFY(QFileInfo::exists(stageScript));

		QProcess stageProc;
		stageProc.start(QStringLiteral("/bin/sh"), {stageScript, fakeBuildDir, resPayload, pluginsLua});
		QVERIFY(stageProc.waitForFinished(10000));
		QCOMPARE(stageProc.exitStatus(), QProcess::NormalExit);
		QCOMPARE(stageProc.exitCode(), 0);

		// Confirm native modules stayed out of Resources/payload and landed in PlugIns/lua.
		QVERIFY(!QFileInfo::exists(QDir(resPayload).filePath(QStringLiteral("lua/lpeg.so"))));
		QVERIFY(!QFileInfo::exists(QDir(resPayload).filePath(QStringLiteral("socket/core.so"))));
		QVERIFY(!QFileInfo::exists(QDir(resPayload).filePath(QStringLiteral("mime/core.so"))));
		QVERIFY(QFileInfo::exists(QDir(pluginsLua).filePath(QStringLiteral("lua/lpeg.so"))));
		QVERIFY(QFileInfo::exists(QDir(pluginsLua).filePath(QStringLiteral("socket/core.so"))));
		QVERIFY(QFileInfo::exists(QDir(pluginsLua).filePath(QStringLiteral("mime/core.so"))));
		QVERIFY(QFileInfo::exists(QDir(resPayload).filePath(QStringLiteral("lua/re.lua"))));
		QVERIFY(QFileInfo::exists(QDir(resPayload).filePath(QStringLiteral("lua/json/util.lua"))));
		QVERIFY(QFileInfo::exists(QDir(resPayload).filePath(QStringLiteral("socket/http.lua"))));
#else
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("lua/re.lua")),
		                       QByteArrayLiteral("-- re")));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("lua/json/util.lua")),
		                       QByteArrayLiteral("-- json util")));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("socket/http.lua")),
		                       QByteArrayLiteral("-- socket http")));
		QVERIFY(writeFileBytes(QDir(pluginsLua).filePath(QStringLiteral("lua/lpeg.so")),
		                       QByteArrayLiteral("lpeg-macho")));
		QVERIFY(writeFileBytes(QDir(pluginsLua).filePath(QStringLiteral("socket/core.so")),
		                       QByteArrayLiteral("socket-macho")));
		QVERIFY(writeFileBytes(QDir(pluginsLua).filePath(QStringLiteral("mime/core.so")),
		                       QByteArrayLiteral("mime-macho")));
#endif

		AppController::syncMacBundlePayloadFromAppDir(appDir, QStringLiteral("QMud"), startupDir);

		const QMap<QString, QByteArray> expected{
		    {QStringLiteral("QMud.conf"),         QByteArrayLiteral("bundle-conf")    },
		    {QStringLiteral("QMud.sqlite"),       QByteArrayLiteral("bundle-prefs-db")},
		    {QStringLiteral("lua/json/util.lua"), QByteArrayLiteral("-- json util")   },
		    {QStringLiteral("lua/lpeg.so"),       QByteArrayLiteral("lpeg-macho")     },
		    {QStringLiteral("lua/re.lua"),        QByteArrayLiteral("-- re")          },
		    {QStringLiteral("mime/core.so"),      QByteArrayLiteral("mime-macho")     },
		    {QStringLiteral("socket/core.so"),    QByteArrayLiteral("socket-macho")   },
		    {QStringLiteral("socket/http.lua"),   QByteArrayLiteral("-- socket http") },
		    {QStringLiteral("worlds/sample.qdl"), QByteArrayLiteral("<world/>")       },
		};
		QCOMPARE(collectFileTree(startupDir), expected);
		QVERIFY(!QFileInfo::exists(QDir(startupDir).filePath(QStringLiteral("QMud"))));
	}

	void tst_MacBundlePayloadSync::syncsLegacyContentsMacOsBundleEquivalently()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());

		const QString legacyAppDir =
		    QDir(tempDir.path()).filePath(QStringLiteral("Legacy.app/Contents/MacOS"));
		const QString newAppDir = QDir(tempDir.path()).filePath(QStringLiteral("New.app/Contents/MacOS"));
		const QString newResDir =
		    QDir(tempDir.path()).filePath(QStringLiteral("New.app/Contents/Resources/payload"));
		const QString newPlugDir =
		    QDir(tempDir.path()).filePath(QStringLiteral("New.app/Contents/PlugIns/lua"));
		const QString legacyOut = QDir(tempDir.path()).filePath(QStringLiteral("out-legacy"));
		const QString newOut    = QDir(tempDir.path()).filePath(QStringLiteral("out-new"));

		// Populate legacy bundle with everything directly under Contents/MacOS.
		QVERIFY(writeFileBytes(QDir(legacyAppDir).filePath(QStringLiteral("QMud")),
		                       QByteArrayLiteral("macho-exe")));
		QVERIFY(writeFileBytes(QDir(legacyAppDir).filePath(QStringLiteral("QMud.sqlite")),
		                       QByteArrayLiteral("prefs-db")));
		QVERIFY(writeFileBytes(QDir(legacyAppDir).filePath(QStringLiteral("lua/re.lua")),
		                       QByteArrayLiteral("-- re")));
		QVERIFY(writeFileBytes(QDir(legacyAppDir).filePath(QStringLiteral("socket/http.lua")),
		                       QByteArrayLiteral("-- http")));
		QVERIFY(writeFileBytes(QDir(legacyAppDir).filePath(QStringLiteral("socket/core.so")),
		                       QByteArrayLiteral("socket-macho")));
		QVERIFY(writeFileBytes(QDir(legacyAppDir).filePath(QStringLiteral("ssl/core.so")),
		                       QByteArrayLiteral("ssl-macho")));

		// Populate new-style bundle with the same files split across Resources/payload and PlugIns/lua.
		QVERIFY(
		    writeFileBytes(QDir(newAppDir).filePath(QStringLiteral("QMud")), QByteArrayLiteral("macho-exe")));
		QVERIFY(writeFileBytes(QDir(newResDir).filePath(QStringLiteral("QMud.sqlite")),
		                       QByteArrayLiteral("prefs-db")));
		QVERIFY(writeFileBytes(QDir(newResDir).filePath(QStringLiteral("lua/re.lua")),
		                       QByteArrayLiteral("-- re")));
		QVERIFY(writeFileBytes(QDir(newResDir).filePath(QStringLiteral("socket/http.lua")),
		                       QByteArrayLiteral("-- http")));
		QVERIFY(writeFileBytes(QDir(newPlugDir).filePath(QStringLiteral("socket/core.so")),
		                       QByteArrayLiteral("socket-macho")));
		QVERIFY(writeFileBytes(QDir(newPlugDir).filePath(QStringLiteral("ssl/core.so")),
		                       QByteArrayLiteral("ssl-macho")));

		AppController::syncMacBundlePayloadFromAppDir(legacyAppDir, QStringLiteral("QMud"), legacyOut);
		AppController::syncMacBundlePayloadFromAppDir(newAppDir, QStringLiteral("QMud"), newOut);

		const QMap<QString, QByteArray> expected{
		    {QStringLiteral("QMud.sqlite"),     QByteArrayLiteral("prefs-db")    },
		    {QStringLiteral("lua/re.lua"),      QByteArrayLiteral("-- re")       },
		    {QStringLiteral("socket/core.so"),  QByteArrayLiteral("socket-macho")},
		    {QStringLiteral("socket/http.lua"), QByteArrayLiteral("-- http")     },
		    {QStringLiteral("ssl/core.so"),     QByteArrayLiteral("ssl-macho")   },
		};
		const QMap<QString, QByteArray> legacyTree = collectFileTree(legacyOut);
		const QMap<QString, QByteArray> newTree    = collectFileTree(newOut);
		QCOMPARE(legacyTree, expected);
		QCOMPARE(newTree, legacyTree);
		QVERIFY(!QFileInfo::exists(QDir(legacyOut).filePath(QStringLiteral("QMud"))));
		QVERIFY(!QFileInfo::exists(QDir(newOut).filePath(QStringLiteral("QMud"))));
	}

	void tst_MacBundlePayloadSync::preservesExistingPrefsWorldAndDatabaseFiles()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());

		const QString appDir = QDir(tempDir.path()).filePath(QStringLiteral("QMud.app/Contents/MacOS"));
		const QString resPayload =
		    QDir(tempDir.path()).filePath(QStringLiteral("QMud.app/Contents/Resources/payload"));
		const QString pluginsLua =
		    QDir(tempDir.path()).filePath(QStringLiteral("QMud.app/Contents/PlugIns/lua"));
		const QString   startupDir = QDir(tempDir.path()).filePath(QStringLiteral("startup"));
		const QDateTime olderTime  = QDateTime::fromSecsSinceEpoch(1700000000, QTimeZone::UTC);
		const QDateTime newerTime  = QDateTime::fromSecsSinceEpoch(1700003600, QTimeZone::UTC);

		// Existing user data in startupDir (older timestamps so any overwrite bug would trigger).
		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("QMud.sqlite")),
		                       QByteArrayLiteral("user-prefs-db"), olderTime));
		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("QMud.conf")),
		                       QByteArrayLiteral("user-conf"), olderTime));
		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("worlds/myworld.qdl")),
		                       QByteArrayLiteral("<user-world/>"), olderTime));
		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("mapper_state.db")),
		                       QByteArrayLiteral("user-mapper-db"), olderTime));
		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("help.db")),
		                       QByteArrayLiteral("old-help-db"), olderTime));
		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("lua/re.lua")),
		                       QByteArrayLiteral("-- old re"), olderTime));
		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("socket/core.so")),
		                       QByteArrayLiteral("old-socket-so"), olderTime));

		// Newer bundled payload in QMud.app.
		QVERIFY(writeFileBytes(QDir(appDir).filePath(QStringLiteral("QMud")), QByteArrayLiteral("macho-exe"),
		                       newerTime));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("QMud.sqlite")),
		                       QByteArrayLiteral("bundle-prefs-db"), newerTime));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("QMud.conf")),
		                       QByteArrayLiteral("bundle-conf"), newerTime));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("worlds/myworld.qdl")),
		                       QByteArrayLiteral("<bundle-world/>"), newerTime));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("mapper_state.db")),
		                       QByteArrayLiteral("bundle-mapper-db"), newerTime));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("help.db")),
		                       QByteArrayLiteral("new-help-db"), newerTime));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("lua/re.lua")),
		                       QByteArrayLiteral("-- new re"), newerTime));
		QVERIFY(writeFileBytes(QDir(pluginsLua).filePath(QStringLiteral("socket/core.so")),
		                       QByteArrayLiteral("new-socket-so"), newerTime));

		AppController::syncMacBundlePayloadFromAppDir(appDir, QStringLiteral("QMud"), startupDir);

		// User prefs, worlds, and custom DBs must stay untouched.
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("QMud.sqlite"))),
		         QByteArrayLiteral("user-prefs-db"));
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("QMud.conf"))),
		         QByteArrayLiteral("user-conf"));
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("worlds/myworld.qdl"))),
		         QByteArrayLiteral("<user-world/>"));
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("mapper_state.db"))),
		         QByteArrayLiteral("user-mapper-db"));

		// Newer help.db, scripts, and Lua C modules should update.
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("help.db"))),
		         QByteArrayLiteral("new-help-db"));
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("lua/re.lua"))),
		         QByteArrayLiteral("-- new re"));
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("socket/core.so"))),
		         QByteArrayLiteral("new-socket-so"));
	}

	void tst_MacBundlePayloadSync::skipsQmudDefaultsWhenLegacyMushclientFilesExist()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());

		const QString appDir = QDir(tempDir.path()).filePath(QStringLiteral("QMud.app/Contents/MacOS"));
		const QString resPayload =
		    QDir(tempDir.path()).filePath(QStringLiteral("QMud.app/Contents/Resources/payload"));
		const QString startupDir = QDir(tempDir.path()).filePath(QStringLiteral("startup"));

		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("mushclient_prefs.sqlite")),
		                       QByteArrayLiteral("legacy-prefs")));
		QVERIFY(writeFileBytes(QDir(startupDir).filePath(QStringLiteral("MUSHCLIENT.INI")),
		                       QByteArrayLiteral("legacy-ini")));

		QVERIFY(
		    writeFileBytes(QDir(appDir).filePath(QStringLiteral("QMud")), QByteArrayLiteral("macho-exe")));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("QMud.sqlite")),
		                       QByteArrayLiteral("bundle-prefs-db")));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("QMud.conf")),
		                       QByteArrayLiteral("bundle-conf")));
		QVERIFY(writeFileBytes(QDir(resPayload).filePath(QStringLiteral("lua/re.lua")),
		                       QByteArrayLiteral("-- re")));

		AppController::syncMacBundlePayloadFromAppDir(appDir, QStringLiteral("QMud"), startupDir);

		QVERIFY(!QFileInfo::exists(QDir(startupDir).filePath(QStringLiteral("QMud.sqlite"))));
		QVERIFY(!QFileInfo::exists(QDir(startupDir).filePath(QStringLiteral("QMud.conf"))));
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("mushclient_prefs.sqlite"))),
		         QByteArrayLiteral("legacy-prefs"));
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("MUSHCLIENT.INI"))),
		         QByteArrayLiteral("legacy-ini"));
		QCOMPARE(readFileBytes(QDir(startupDir).filePath(QStringLiteral("lua/re.lua"))),
		         QByteArrayLiteral("-- re"));
	}
} // namespace

QTEST_GUILESS_MAIN(tst_MacBundlePayloadSync)

#include "tst_MacBundlePayloadSync.moc"

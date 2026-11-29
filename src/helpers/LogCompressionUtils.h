/*
 * QMud Project
 * Copyright (c) 2026 Panagiotis Kalogiratos (Nodens)
 *
 * File: LogCompressionUtils.h
 * Role: Shared gzip file-compression helpers used by logging-related features.
 */

#ifndef QMUD_LOGCOMPRESSIONUTILS_H
#define QMUD_LOGCOMPRESSIONUTILS_H

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QString>
#include <QTemporaryFile>
#include <atomic>
#include <optional>
#include <zlib.h>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <unistd.h>
#endif

namespace QMudBulkLogCompression
{
	inline constinit QBasicMutex          publicationMutex;
	inline constinit std::atomic<quint64> generation{0};

	/**
	 * @brief Starts a bulk job and invalidates any earlier job.
	 * @return Generation of the new job.
	 */
	inline quint64                        begin()
	{
		const QMutexLocker lock(&publicationMutex);
		return generation.fetch_add(1, std::memory_order_relaxed) + 1;
	}

	/** @brief Stops bulk compression before a world opens a log file. */
	inline void cancel()
	{
		const QMutexLocker lock(&publicationMutex);
		generation.fetch_add(1, std::memory_order_relaxed);
	}

	/**
	 * @brief Checks whether a bulk job can continue.
	 * @param job Generation acquired when the job started.
	 * @return Whether the job is still current.
	 */
	inline bool isCurrent(quint64 job)
	{
		return generation.load(std::memory_order_relaxed) == job;
	}
} // namespace QMudBulkLogCompression

/** @brief Selects what to do when the default gzip archive already exists. */
enum class QMudLogArchiveCollision
{
	Replace,
	Number
};

/**
 * @brief Finds a free log name in the rotation sequence.
 * @param baseName Original log path.
 * @param excludedName Path to skip even if it is free.
 * @return First name with neither a plain file nor a gzip archive.
 */
inline QString qmudNextAvailableLogFileName(const QString &baseName, const QString &excludedName)
{
	const QFileInfo info(baseName);
	const QString   fileName  = info.fileName();
	const qsizetype lastDot   = fileName.lastIndexOf(QLatin1Char('.'));
	const qsizetype split     = lastDot > 0 && lastDot < fileName.size() - 1 ? lastDot : fileName.size();
	const QString   stem      = fileName.left(split);
	const QString   suffix    = fileName.mid(split);
	QString         candidate = baseName;
	for (int number = 2; candidate == excludedName || QFileInfo::exists(candidate) ||
	                     QFileInfo::exists(candidate + QStringLiteral(".gz")) ||
	                     QFileInfo(candidate + QStringLiteral(".gz")).isSymLink();
	     ++number)
	{
		const QString numbered = stem + QLatin1Char('-') + QString::number(number) + suffix;
		candidate = info.path() == QStringLiteral(".") ? numbered : QDir(info.path()).filePath(numbered);
	}
	return candidate;
}

/**
 * @brief Compresses one file in place using gzip.
 *
 * Removes the original after the gzip archive has been finalized and published.
 *
 * @param sourceFileName Source file path.
 * @param collisionPolicy Whether an existing archive can be replaced.
 * @param errorMessage Optional output error details on failure.
 * @param rotationBaseName Original filename for numbering, or empty to use the source name.
 * @param bulkJob Optional job generation for cancellable numbered compression.
 * @return `true` when the archive is published and the source is removed.
 */
inline bool qmudGzipFileInPlace(const QString &sourceFileName, QMudLogArchiveCollision collisionPolicy,
                                QString *errorMessage, const QString &rotationBaseName = {},
                                std::optional<quint64> bulkJob = std::nullopt)
{
	if (bulkJob && !QMudBulkLogCompression::isCurrent(*bulkJob))
		return false;

	QFile source(sourceFileName);
	if (!source.open(QIODevice::ReadOnly))
	{
		if (errorMessage)
			*errorMessage = QStringLiteral("Could not open \"%1\" for reading").arg(sourceFileName);
		return false;
	}

	QString        compressedName   = sourceFileName + QStringLiteral(".gz");
	QString        outputPath       = compressedName;
	const bool     preserveArchives = collisionPolicy == QMudLogArchiveCollision::Number;
	QTemporaryFile staged(QFileInfo(sourceFileName).dir().filePath(QStringLiteral(".qmud-gzip-XXXXXX.gz")));
	if (preserveArchives)
	{
		if (!staged.open())
		{
			if (errorMessage)
				*errorMessage = QStringLiteral("Could not stage gzip for \"%1\": %2")
				                    .arg(sourceFileName, staged.errorString());
			return false;
		}
		outputPath = staged.fileName();
#ifndef Q_OS_UNIX
		staged.close();
#endif
	}
	else
		QFile::remove(outputPath);

	gzFile gz = nullptr;
#ifdef Q_OS_UNIX
	if (preserveArchives)
	{
		// A restrictive umask can make the staging path read-only. Qt retains its original handle.
		const int descriptor = ::fcntl(staged.handle(), F_DUPFD_CLOEXEC, 0);
		if (descriptor >= 0)
		{
			gz = gzdopen(descriptor, "wb");
			if (!gz)
				::close(descriptor);
		}
	}
	else
#endif
	{
		const QByteArray compressedNameBytes = QFile::encodeName(outputPath);
		gz                                   = gzopen(compressedNameBytes.constData(), "wb");
	}
	if (!gz)
	{
		if (errorMessage)
			*errorMessage = QStringLiteral("Could not open \"%1\" for gzip writing").arg(compressedName);
		return false;
	}

	constexpr qint64 kChunkSize = 64 * 1024;
	QByteArray       chunk;
	chunk.resize(kChunkSize);
	while (!source.atEnd())
	{
		if (bulkJob && !QMudBulkLogCompression::isCurrent(*bulkJob))
		{
			gzclose(gz);
			return false;
		}
		const qint64 bytesRead = source.read(chunk.data(), kChunkSize);
		if (bytesRead < 0)
		{
			if (errorMessage)
				*errorMessage =
				    QStringLiteral("Could not read \"%1\" for gzip compression").arg(sourceFileName);
			gzclose(gz);
			if (!preserveArchives)
				QFile::remove(outputPath);
			return false;
		}
		if (bytesRead == 0)
			continue;
		const int expected = static_cast<int>(bytesRead);
		const int written  = gzwrite(gz, chunk.constData(), static_cast<unsigned int>(expected));
		if (written != expected)
		{
			int         zError   = Z_OK;
			const char *zMessage = gzerror(gz, &zError);
			if (errorMessage)
				*errorMessage =
				    (zMessage && zError != Z_OK)
				        ? QStringLiteral("gzip write failed: %1").arg(QString::fromLatin1(zMessage))
				        : QStringLiteral("gzip write failed for \"%1\"").arg(sourceFileName);
			gzclose(gz);
			if (!preserveArchives)
				QFile::remove(outputPath);
			return false;
		}
	}

	if (gzclose(gz) != Z_OK)
	{
		if (errorMessage)
			*errorMessage = QStringLiteral("Could not finalize gzip file \"%1\"").arg(compressedName);
		if (!preserveArchives)
			QFile::remove(outputPath);
		return false;
	}

#ifdef Q_OS_UNIX
	if (preserveArchives)
	{
		staged.close();
		// Keep the directory and umask defaults used by gzip for new archives.
		QFile permissionsFile(outputPath + QStringLiteral(".permissions.gz"));
		if (!permissionsFile.open(QIODevice::WriteOnly | QIODevice::NewOnly))
		{
			if (errorMessage)
				*errorMessage = QStringLiteral("Could not determine permissions for gzip file \"%1\": %2")
				                    .arg(compressedName, permissionsFile.errorString());
			return false;
		}
		constexpr auto effectivePermissions = QFile::ReadUser | QFile::WriteUser | QFile::ExeUser;
		const auto     archivePermissions   = permissionsFile.permissions() & ~effectivePermissions;
		if (!permissionsFile.remove() ||
		    ((staged.permissions() & ~effectivePermissions) != archivePermissions &&
		     !staged.setPermissions(archivePermissions)))
		{
			if (errorMessage)
				*errorMessage =
				    QStringLiteral("Could not prepare permissions for gzip file \"%1\"").arg(compressedName);
			return false;
		}
	}
#endif

	QMutexLocker publicationLock(bulkJob ? &QMudBulkLogCompression::publicationMutex : nullptr);
	if (bulkJob && !QMudBulkLogCompression::isCurrent(*bulkJob))
		return false;

	if (preserveArchives)
	{
		const QString baseName = rotationBaseName.isEmpty() ? sourceFileName : rotationBaseName;
		while (!staged.rename(compressedName))
		{
			if (bulkJob)
				publicationLock.unlock();
			const QFileInfo occupied(compressedName);
			if (!occupied.exists() && !occupied.isSymLink())
			{
				if (errorMessage)
					*errorMessage = QStringLiteral("Could not publish gzip file \"%1\": %2")
					                    .arg(compressedName, staged.errorString());
				return false;
			}
			compressedName = qmudNextAvailableLogFileName(baseName, baseName) + QStringLiteral(".gz");
			if (bulkJob)
			{
				publicationLock.relock();
				if (!QMudBulkLogCompression::isCurrent(*bulkJob))
					return false;
			}
		}
		staged.setAutoRemove(false);
	}

	source.close();
	if (!QFile::remove(sourceFileName))
	{
		if (errorMessage)
			*errorMessage = QStringLiteral("Created \"%1\" but could not remove \"%2\"")
			                    .arg(compressedName, sourceFileName);
		return false;
	}

	return true;
}

#endif // QMUD_LOGCOMPRESSIONUTILS_H

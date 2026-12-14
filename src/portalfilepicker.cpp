// Adapted from Omacut (David Heinemeier Hansson, MIT), for notebook files.
#include "portalfilepicker.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFileInfo>
#include <QRandomGenerator>

namespace {
struct FilterRule { uint type; QString pattern; };
using FilterRules = QList<FilterRule>;
struct Filter { QString name; FilterRules rules; };
using Filters = QList<Filter>;

QDBusArgument &operator<<(QDBusArgument &argument, const FilterRule &rule) {
    argument.beginStructure();
    argument << rule.type << rule.pattern;
    argument.endStructure();
    return argument;
}
const QDBusArgument &operator>>(const QDBusArgument &argument, FilterRule &rule) {
    argument.beginStructure();
    argument >> rule.type >> rule.pattern;
    argument.endStructure();
    return argument;
}
QDBusArgument &operator<<(QDBusArgument &argument, const Filter &filter) {
    argument.beginStructure();
    argument << filter.name << filter.rules;
    argument.endStructure();
    return argument;
}
const QDBusArgument &operator>>(const QDBusArgument &argument, Filter &filter) {
    argument.beginStructure();
    argument >> filter.name >> filter.rules;
    argument.endStructure();
    return argument;
}

QByteArray portalFolder(const QString &folder) { return folder.toUtf8() + '\0'; }
constexpr auto service = "org.freedesktop.portal.Desktop";
constexpr auto requestInterface = "org.freedesktop.portal.Request";
}

PortalFilePicker::PortalFilePicker(QObject *parent) : FilePicker(parent) {
    static const bool registered = [] {
        qDBusRegisterMetaType<FilterRule>();
        qDBusRegisterMetaType<FilterRules>();
        qDBusRegisterMetaType<Filter>();
        qDBusRegisterMetaType<Filters>();
        return true;
    }();
    Q_UNUSED(registered);
}

PortalFilePicker::~PortalFilePicker() { closePendingRequest(); }

void PortalFilePicker::openNotebook(const QString &folder) {
    const Filter notebooks{tr("Jupyter notebooks"), {{0, "*.ipynb"}}};
    requestFile("OpenFile", tr("Open Notebook"),
                {{"modal", true}, {"current_folder", portalFolder(folder)},
                 {"filters", QVariant::fromValue(Filters{notebooks, {tr("All files"), {{0, "*"}}}})},
                 {"current_filter", QVariant::fromValue(notebooks)}}, Action::Open);
}

void PortalFilePicker::saveNotebook(const QString &suggestedPath) {
    const QFileInfo target(suggestedPath);
    const Filter notebooks{tr("Jupyter notebooks"), {{0, "*.ipynb"}}};
    requestFile("SaveFile", tr("Save Notebook"),
                {{"modal", true}, {"current_folder", portalFolder(target.absolutePath())},
                 {"current_name", target.fileName()}, {"filters", QVariant::fromValue(Filters{notebooks})}}, Action::Save);
}

void PortalFilePicker::openTheme() {
    const Filter themes{tr("JSON themes"), {{0, "*.json"}}};
    requestFile("OpenFile", tr("Import Theme"),
                {{"modal", true}, {"current_folder", portalFolder(QDir::homePath())},
                 {"filters", QVariant::fromValue(Filters{themes})}}, Action::Theme);
}

bool PortalFilePicker::connectToRequestPath(const QString &path) {
    m_pendingPath = path;
    return QDBusConnection::sessionBus().connect(service, path, requestInterface, "Response",
                                                  this, SLOT(handleResponse(uint,QVariantMap)));
}

void PortalFilePicker::disconnectFromRequestPath() {
    if (!m_pendingPath.isEmpty())
        QDBusConnection::sessionBus().disconnect(service, m_pendingPath, requestInterface, "Response",
                                                 this, SLOT(handleResponse(uint,QVariantMap)));
}

void PortalFilePicker::closePendingRequest() {
    if (!m_pendingPath.isEmpty())
        QDBusConnection::sessionBus().send(QDBusMessage::createMethodCall(service, m_pendingPath, requestInterface, "Close"));
}

void PortalFilePicker::requestFile(const QString &method, const QString &title, QVariantMap options, Action action) {
    closePendingRequest();
    clearPending();
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit failed(tr("The XDG desktop portal file chooser is not available."));
        return;
    }
    const auto token = QStringLiteral("nbinspect_%1").arg(QRandomGenerator::global()->generate());
    options.insert("handle_token", token);
    auto sender = bus.baseService().mid(1);
    sender.replace('.', '_');
    const auto predicted = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
    m_pendingAction = action;
    // Register the response match before asking the portal to show its dialog.
    if (!connectToRequestPath(predicted)) {
        clearPending();
        emit failed(tr("Could not listen for the portal file picker response."));
        return;
    }
    const int generation = ++m_pendingGeneration;
    auto request = QDBusMessage::createMethodCall(service, "/org/freedesktop/portal/desktop",
                                                  "org.freedesktop.portal.FileChooser", method);
    request << QString() << title << options;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(request), this);
    m_pendingWatcher = watcher;
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, generation] {
        const QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();
        if (m_pendingWatcher == watcher)
            m_pendingWatcher = nullptr;
        if (generation != m_pendingGeneration || m_pendingAction == Action::None)
            return;
        if (reply.isError()) {
            clearPending();
            emit failed(tr("The portal file picker failed: %1").arg(reply.error().message()));
            return;
        }
        if (reply.value().path() != m_pendingPath) {
            disconnectFromRequestPath();
            if (!connectToRequestPath(reply.value().path())) {
                clearPending();
                emit failed(tr("Could not listen for the portal file picker response."));
            }
        }
    });
}

void PortalFilePicker::handleResponse(uint response, const QVariantMap &results) {
    const auto action = m_pendingAction;
    clearPending();
    const auto uris = results.value("uris").toStringList();
    if (response == 1) {
        emit cancelled();
    } else if (response != 0 || uris.isEmpty() || !QUrl(uris.first()).isLocalFile()) {
        emit failed(tr("The portal did not return a local file."));
    } else if (action == Action::Open) {
        emit openSelected(QUrl(uris.first()));
    } else if (action == Action::Save) {
        emit saveSelected(QUrl(uris.first()));
    } else if (action == Action::Theme) {
        emit themeSelected(QUrl(uris.first()));
    }
}

void PortalFilePicker::clearPending() {
    if (m_pendingWatcher) {
        m_pendingWatcher->deleteLater();
        m_pendingWatcher = nullptr;
    }
    disconnectFromRequestPath();
    m_pendingPath.clear();
    m_pendingAction = Action::None;
}

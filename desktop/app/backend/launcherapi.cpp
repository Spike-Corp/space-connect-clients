#include "launcherapi.h"

#include "launcherjson.h"
#include "../path.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QHttpPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QDir>
#include <QProcess>
#include <QPointer>
// Downloads/auto-update usam esses em TODAS as plataformas (não só Linux) —
// ficar dentro do #elif Q_OS_LINUX quebrava o build do Windows (C2653).
#include <QStandardPaths>
#include <QDesktopServices>
#include <QRegularExpression>
#include <QSet>
#if defined(Q_OS_WIN)
#include <windows.h>
#pragma comment(lib, "winmm.lib")
#endif
#include <QSysInfo>
#include <QUuid>
#include <QUrl>
#include <QUrlQuery>

#include <cmath>
#include <stdexcept>

namespace {
QJsonObject errorObject(const QJsonObject& root)
{
    return root.value(QStringLiteral("error")).toObject();
}

QString responseErrorMessage(const QJsonObject& root, const QString& fallback)
{
    const QJsonObject error = errorObject(root);
    const QString code = error.value(QStringLiteral("code")).toString();
    if (code == QStringLiteral("PLAN_EXPIRED"))
        return LauncherApi::tr("Your plan has expired. Renew it before starting this machine.");
    if (code == QStringLiteral("INSUFFICIENT_BALANCE"))
        return LauncherApi::tr("Your plan does not have enough hours to start this machine.");
    if (code == QStringLiteral("MACHINE_OPERATION_IN_PROGRESS") || code == QStringLiteral("ACTIVE_SESSION_EXISTS"))
        return LauncherApi::tr("Another operation is in progress on this machine. Wait for it to finish.");
    if (code == QStringLiteral("COOLDOWN_ACTIVE"))
        return LauncherApi::tr("Wait for this machine's cooldown before starting it again.");
    if (code == QStringLiteral("ACCOUNT_CHANGED"))
        return LauncherApi::tr("Your account changed. Please sign in again.");
    if (code == QStringLiteral("MACHINE_NOT_FOUND"))
        return LauncherApi::tr("This machine is no longer available to your account.");
    if (code == QStringLiteral("CLIENT_TLS_ERROR"))
        return LauncherApi::tr("The secure connection could not be verified. Check your network and system clock.");
    const QString message = error.value(QStringLiteral("message")).toString().trimmed();
    return message.isEmpty() ? fallback : message;
}

bool retryableStatusFailure(int status, const QJsonObject& root, bool allowStatusFallback = true)
{
    const QString code = errorObject(root).value(QStringLiteral("code")).toString();
    if (code == QStringLiteral("CLIENT_TRANSIENT_NETWORK_ERROR")) return true;
    if (!code.isEmpty()) {
        // Erros de negócio do backend agora informam retryable por código (ver
        // launcher.routes.ts::errorResponse) — ex.: GPU_LICENSE_NOT_READY/
        // CONNECTION_NOT_READY são esperas legítimas (licença/streaming ainda
        // confirmando), não erros definitivos. Respeitar o que o backend manda
        // em vez de assumir sempre "não retryable" pra qualquer erro com code.
        return errorObject(root).value(QStringLiteral("retryable")).toBool(false);
    }
    // Sem "code" nenhum, a única pista é o status HTTP — isso é um padrão
    // conhecido e testado pra leituras de /status (máquina ainda inicializando
    // sem classificação de erro ainda). Pra /connection, uma resposta sem
    // "code" é inesperada/genuína o bastante pra não merecer o mesmo benefício
    // da dúvida (allowStatusFallback=false lá) — evita loop de retry silencioso
    // num erro que o próprio backend não conseguiu nem classificar.
    if (!allowStatusFallback) return false;
    return status == 408 || status == 429 || status == 500 ||
           status == 502 || status == 503 || status == 504;
}
}

LauncherApi::LauncherApi(QObject* parent, const QUrl& apiBase)
    : QObject(parent), m_ApiBase(apiBase)
{
    m_RefreshTimer.setSingleShot(true);
    connect(&m_RefreshTimer, &QTimer::timeout, this, &LauncherApi::refreshTokens);
    m_ManagementTimer.setInterval(15000);
    connect(&m_ManagementTimer, &QTimer::timeout, this, &LauncherApi::refreshManagement);
    connect(this, &LauncherApi::loggedInChanged, this, [this]() {
        if (m_LoggedIn) {
            m_ManagementTimer.start();
            refreshManagement();
            fetchMachines();
        } else {
            m_ManagementTimer.stop();
        }
    });

    QSettings settings;
    m_RememberMe = settings.value(QStringLiteral("auth/rememberMe"), true).toBool();
    m_SavedEmail = settings.value(QStringLiteral("auth/email")).toString();
    m_SelectedMachineId = settings.value(QStringLiteral("launcher/selectedMachineId")).toString();

    // Discord Rich Presence: busca o app id no backend (rota pública /health) e
    // cacheia no QSettings — o RichPresenceManager lê de lá quando o stream começa.
    // Assim trocar o app id do Discord não exige rebuild do app.
    request("GET", QStringLiteral("health"), QJsonObject(), false,
            [](int status, const QJsonObject& root) {
                if (status < 200 || status >= 300) return;
                const QString appId = root.value(QStringLiteral("discordAppId")).toString();
                QSettings s;
                if (!appId.isEmpty())
                    s.setValue(QStringLiteral("launcher/discordAppId"), appId);
                else
                    s.remove(QStringLiteral("launcher/discordAppId"));
            });
    if (m_RememberMe && !m_SavedEmail.isEmpty()) {
        const qint64 savedAt = settings.value(QStringLiteral("auth/savedAt"), 0).toLongLong();
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 kThirtyDaysMs = 30LL * 24 * 60 * 60 * 1000;
        if (savedAt > 0 && (now - savedAt) < kThirtyDaysMs) {
            m_RefreshToken = settings.value(QStringLiteral("auth/refreshToken")).toString();
            m_Email = m_SavedEmail;
            if (!m_RefreshToken.isEmpty()) {
                // NÃO marcar m_LoggedIn aqui. A tela inicial é SEMPRE a LoginView e a
                // navegação do main.qml só reage à MUDANÇA de loggedIn. Marcando true
                // às cegas no construtor, um login manual posterior não mudava o valor,
                // loggedInChanged nunca era emitido e o app ficava preso na tela de
                // login mesmo já autenticado (relatos "digito a senha e não acontece
                // nada", com loggedIn=true no report). Quem confirma a sessão salva é o
                // refreshTokens(), que emite a transição false -> true e navega.
                QTimer::singleShot(100, this, &LauncherApi::refreshTokens);
            }
        }
    }

    scanForUnreportedCrashDumps();
}

QNetworkReply* LauncherApi::streamRequest(quint64 account, const QByteArray& method, const QString& path,
                                        const QJsonObject& body, QObject& receiver, StreamResponseHandler handler)
{
    if (!m_LoggedIn || account != m_AuthGeneration) {
        QTimer::singleShot(0, &receiver, [handler]() {
            handler(401, {{QStringLiteral("error"), QJsonObject{
                {QStringLiteral("code"), QStringLiteral("ACCOUNT_CHANGED")}}}});
        });
        return nullptr;
    }
    QPointer<QObject> scope(&receiver);
    auto* reply = request(method, path, body, true,
                         [scope, handler](int status, const QJsonObject& root) {
        if (scope) handler(status, root);
    }, false, 100000);
    connect(&receiver, &QObject::destroyed, reply, &QNetworkReply::abort);
    return reply;
}

void LauncherApi::login(const QString& email, const QString& password)
{
    if (m_Busy)
        return;

    setBusy(true);
    setError(QString());

    // Try logging in directly first, without minting a reCAPTCHA token — most
    // logins are legitimate and don't need one, so this avoids popping open a
    // browser window on every single attempt. The backend only replies with
    // RECAPTCHA_REQUIRED (handled in attemptLogin() below) once this e-mail has
    // shown recent suspicious activity, at which point we step up and fetch one.
    attemptLogin(email.trimmed(), password, QString());
}

void LauncherApi::attemptLogin(const QString& email, const QString& password, const QString& recaptchaToken)
{
    const quint64 account = m_AuthGeneration;
    QJsonObject body{
        {QStringLiteral("email"), email},
        {QStringLiteral("password"), password},
        {QStringLiteral("deviceId"), deviceId()},
        {QStringLiteral("name"), QSysInfo::prettyProductName()},
        {QStringLiteral("platform"), platformName()},
        {QStringLiteral("appVersion"), QCoreApplication::applicationVersion()},
    };
    if (!recaptchaToken.isEmpty()) {
        body.insert(QStringLiteral("recaptchaToken"), recaptchaToken);
    }

    request("POST", QStringLiteral("auth/login"), body, false,
            [this, email, password, account](int status, const QJsonObject& root) {
                if (account != m_AuthGeneration) return;
                const QJsonObject error = errorObject(root);
                if (status == 400
                        && error.value(QStringLiteral("code")).toString() == QStringLiteral("RECAPTCHA_REQUIRED")) {
                    // Step up: this is the only path that opens a browser window.
                    m_Recaptcha.fetch(QStringLiteral("login"),
                            [this, email, password, account](const QString& recaptchaToken) {
                                if (account != m_AuthGeneration) return;
                                if (recaptchaToken.isEmpty()) {
                                    setBusy(false);
                                    setError(QStringLiteral(
                                            "Não foi possível concluir a verificação de segurança. Tente novamente."));
                                    return;
                                }
                                attemptLogin(email, password, recaptchaToken);
                            });
                    return;
                }
                setBusy(false);
                handleAuthResponse(status, root);
            });
}

void LauncherApi::verifyTwoFactor(const QString& code)
{
    if (m_Busy || m_TempToken.isEmpty())
        return;

    setBusy(true);
    setError(QString());
    const quint64 account = m_AuthGeneration;
    request("POST", QStringLiteral("auth/2fa"),
            QJsonObject{
                {QStringLiteral("tempToken"), m_TempToken},
                {QStringLiteral("code"), code.trimmed()},
            },
            false,
            [this, account](int status, const QJsonObject& root) {
                if (account != m_AuthGeneration) return;
                setBusy(false);
                handleAuthResponse(status, root);
            });
}

void LauncherApi::handleAuthResponse(int status, const QJsonObject& root)
{
    if (status >= 200 && status < 300) {
        emit accountChanging();
        ++m_AuthGeneration;
        m_Refreshing = false;
        m_AccessToken = root.value(QStringLiteral("accessToken")).toString();
        m_RefreshToken = root.value(QStringLiteral("refreshToken")).toString();
        const QJsonObject user = root.value(QStringLiteral("user")).toObject();
        if (!user.value(QStringLiteral("email")).toString().isEmpty()) {
            m_Email = user.value(QStringLiteral("email")).toString();
            emit emailChanged();
        }
        m_TempToken.clear();
        const bool wasLoggedIn = m_LoggedIn;
        m_LoggedIn = !m_AccessToken.isEmpty() && !m_RefreshToken.isEmpty();
        if (wasLoggedIn) {
            cancelConnectionRequests();
            resetAccountData();
            emit managementChanged();
            emit machinesChanged();
            emit statusChanged();
            if (m_LoggedIn) {
                m_ManagementTimer.start();
                refreshManagement();
                fetchMachines();
            }
        }
        // Só emite em mudança real: handlers de navegação reagem a este sinal e
        // emissões espúrias provocavam replaces duplicados no StackView (views
        // duplicadas → dialogs duplicados, ex.: 2 modais de 2FA ao mesmo tempo).
        if (m_LoggedIn != wasLoggedIn)
            emit loggedInChanged();

        QSettings settings;
        if (m_RememberMe) {
            settings.setValue(QStringLiteral("auth/rememberMe"), true);
            settings.setValue(QStringLiteral("auth/refreshToken"), m_RefreshToken);
            settings.setValue(QStringLiteral("auth/email"), m_Email);
            settings.setValue(QStringLiteral("auth/savedAt"), QDateTime::currentMSecsSinceEpoch());
            m_SavedEmail = m_Email;
            emit savedEmailChanged();
        } else {
            settings.setValue(QStringLiteral("auth/rememberMe"), false);
            settings.remove(QStringLiteral("auth/refreshToken"));
            settings.remove(QStringLiteral("auth/savedAt"));
        }

        scheduleRefresh(root.value(QStringLiteral("accessTokenExpiresIn")).toInt(900));
        emit loginSucceeded();
        refreshStatus();
        return;
    }

    const QJsonObject error = errorObject(root);
    const QString code = error.value(QStringLiteral("code")).toString();
    if (code == QStringLiteral("TWO_FACTOR_REQUIRED")) {
        m_TempToken = error.value(QStringLiteral("tempToken")).toString();
        emit twoFactorRequired();
        return;
    }
    setError(error.value(QStringLiteral("message")).toString(
        QStringLiteral("Não foi possível entrar na SpaceCloud")));
}

void LauncherApi::refreshStatus(const QString& machineId)
{
    if (!m_LoggedIn || m_Busy)
        return;

    setBusy(true);
    // Precisa mandar o mesmo machineId usado pra entrar na fila: sem ele o backend
    // não localizava a entrada e o app voltava pro estado "idle", como se o usuário
    // tivesse saído da fila sozinho.
    QString statusPath = QStringLiteral("status");
    const QString targetMachineId = machineId.isEmpty() ? effectiveMachineId() : machineId;
    const quint64 statusGeneration = m_StatusGeneration;
    if (!targetMachineId.isEmpty())
        statusPath += QStringLiteral("?machineId=") + targetMachineId;
    request("GET", statusPath, QJsonObject(), true,
            [this, statusGeneration, targetMachineId](int status, const QJsonObject& root) {
                setBusy(false);
                if (status >= 200 && status < 300)
                    emit machineStatusReceived(targetMachineId, root);
                else if (status != 401)
                    emit machineRequestFailed(targetMachineId, responseErrorMessage(root,
                        tr("Could not refresh this machine. Please try again.")),
                        errorObject(root).value(QStringLiteral("code")).toString(), retryableStatusFailure(status, root));
                if (statusGeneration != m_StatusGeneration || targetMachineId != effectiveMachineId()) {
                    refreshStatus();
                    return;
                }
                if (status >= 200 && status < 300) {
                    applyStatus(root);
                    // Re-checa as máquinas em qualquer transição de estado (não só idle):
                    // quem criou/iniciou a VM pelo SITE tem a máquina registrada, mas o app
                    // podia ter cacheado hasMachine=false num boot anterior e ficar preso em
                    // "Create your PC" mesmo com a VM subindo. Agora atualiza sempre que o
                    // estado muda ou ainda não carregou.
                    if (m_State == QStringLiteral("idle") || !m_MachinesLoaded)
                        fetchMachines();
                    // Se tem sessão/criação rolando, a máquina EXISTE — marca direto pra
                    // não cair no estado "sem VM" enquanto o fetchMachines não responde.
                    if (!m_HasMachine && (m_State == QStringLiteral("starting")
                                          || m_State == QStringLiteral("queued")
                                          || m_State == QStringLiteral("ready"))) {
                        m_HasMachine = true;
                        m_MachinesLoaded = true;
                        emit machinesChanged();
                    }
                }
                else if (status == 404) {
                    fetchMachines();
                }
                else if (status == 401) {
                    refreshTokens();
                }
                else {
                    setError(responseErrorMessage(root,
                        QStringLiteral("Não foi possível atualizar o status")));
                }
            }, false, 30000);
}

void LauncherApi::fetchMachines()
{
    if (!m_LoggedIn)
        return;

    request("GET", QStringLiteral("machines"), QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
                if (status >= 200 && status < 300) {
                    m_PlanLocked = root.value(QStringLiteral("locked")).toBool();
                    m_UpcomingPlanName.clear();
                    m_UpcomingPlanAvailableAt.clear();
                    const QJsonArray upcoming =
                        root.value(QStringLiteral("upcomingEntitlements")).toArray();
                    QSet<QString> upcomingIds;
                    for (const QJsonValue& value : upcoming) {
                        const QString id = value.toObject().value(QStringLiteral("id")).toString();
                        if (!id.isEmpty()) {
                            upcomingIds.insert(id);
                        }
                    }
                    if (!upcoming.isEmpty()) {
                        const QJsonObject next = upcoming.first().toObject();
                        m_UpcomingPlanName =
                            next.value(QStringLiteral("planName")).toString();
                        if (m_UpcomingPlanName.isEmpty()) {
                            m_UpcomingPlanName =
                                next.value(QStringLiteral("planSlug")).toString();
                        }
                        m_UpcomingPlanAvailableAt =
                            next.value(QStringLiteral("availableAt")).toString();
                    }

                    const QJsonArray array = root.value(QStringLiteral("machines")).toArray();
                    QVariantList list;
                    list.reserve(array.size());
                    for (const QJsonValue& value : array) {
                        const QJsonObject machine = value.toObject();
                        const QString id = machine.value(QStringLiteral("id")).toString();
                        if (id.isEmpty())
                            continue;
                        const QString name = machine.value(QStringLiteral("name")).toString();
                        const QString provider = machine.value(QStringLiteral("provider")).toString();
                        QVariantMap entry;
                        entry.insert(QStringLiteral("id"), id);
                        entry.insert(QStringLiteral("name"), name);
                        entry.insert(QStringLiteral("provider"), provider);
                        entry.insert(QStringLiteral("state"), machine.value(QStringLiteral("state")).toString());
                        // Modo de vídeo escolhido pelo cliente ANTES de ligar a VM:
                        // "standard" = NVIDIA VGX normal (padrão, nada muda);
                        // "performance" = display virtual Apollo (Sudo Maker/SudoVDA)
                        // p/ +120 FPS e resoluções custom. Backend antigo não manda:
                        // cai em "standard". Aplicado host-side no connect.
                        entry.insert(QStringLiteral("displayMode"),
                                     machine.value(QStringLiteral("displayMode")).toString() == QStringLiteral("performance")
                                         ? QStringLiteral("performance")
                                         : QStringLiteral("standard"));
                        // Teto de bitrate do tipo de host (plano/provider), definido pelo
                        // backend. Backend antigo não manda: fica ""/0 e o app cai no teto
                        // cacheado da última conexão ou na heurística de GPU.
                        entry.insert(QStringLiteral("bitrateTier"),
                                     machine.value(QStringLiteral("bitrateTier")).toString());
                        entry.insert(QStringLiteral("maxBitrateKbps"),
                                     machine.value(QStringLiteral("maxBitrateKbps")).toInt());
                        entry.insert(QStringLiteral("recommendedBitrateKbps"),
                                     machine.value(QStringLiteral("recommendedBitrateKbps")).toInt());
                        // Saldo do plano ligado à VM (o backend já manda o
                        // entitlement por máquina — horas em HORAS, ex.: 87.5).
                        const QJsonObject entitlement =
                            machine.value(QStringLiteral("entitlement")).toObject();
                        const QString entitlementId =
                            entitlement.value(QStringLiteral("id")).toString();
                        const bool entActive =
                            entitlement.value(QStringLiteral("active")).toBool();
                        const bool entUnlimited =
                            entitlement.value(QStringLiteral("unlimited")).toBool();
                        const double hoursRemaining =
                            entitlement.value(QStringLiteral("hoursRemaining")).toDouble();
                        const double bonusHours =
                            entitlement.value(QStringLiteral("bonusHours")).toDouble();
                        entry.insert(QStringLiteral("planSlug"),
                                     entitlement.value(QStringLiteral("planSlug")).toString());
                        // Status cru do plano (active/grace/expired/canceled) — igual
                        // ao que o site mostra em "Meus produtos", pra o app poder
                        // exibir "Expirada" em vez de deixar a VM travada sem motivo.
                        entry.insert(QStringLiteral("entitlementStatus"),
                                     entitlement.value(QStringLiteral("status")).toString());
                        // Tamanho do disco (pra transferência de disco entre VMs).
                        entry.insert(QStringLiteral("diskGb"),
                                     machine.value(QStringLiteral("specs")).toObject().value(QStringLiteral("diskGb")).toInt());
                        // Nome de exibição vindo do cadastro do produto no banco.
                        entry.insert(QStringLiteral("planName"),
                                     entitlement.value(QStringLiteral("planName")).toString());
                        entry.insert(QStringLiteral("entitlementActive"), entActive);
                        entry.insert(
                            QStringLiteral("upcomingEntitlement"),
                            !entitlementId.isEmpty() && upcomingIds.contains(entitlementId));
                        const QString availableAt =
                            entitlement.value(QStringLiteral("availableAt")).toString();
                        entry.insert(QStringLiteral("availableAt"), availableAt);
                        entry.insert(
                            QStringLiteral("locked"),
                            machine.value(QStringLiteral("locked")).toBool() || !entActive);
                        entry.insert(QStringLiteral("unlimited"), entUnlimited);
                        entry.insert(QStringLiteral("hoursRemaining"), hoursRemaining);
                        entry.insert(QStringLiteral("bonusHours"), bonusHours);
                        // Rótulo pronto pro seletor: "nome (provider) · 87h" —
                        // ajuda a escolher a VM certa quando há 2+ planos.
                        QString display =
                            (name.isEmpty() ? id : name)
                            + (provider.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(provider));
                        if (entActive) {
                            if (entUnlimited) {
                                display += QStringLiteral(" · ") + tr("ilimitado");
                            }
                            else {
                                display += QStringLiteral(" · %1h").arg(
                                    hoursRemaining, 0, 'f', hoursRemaining == std::floor(hoursRemaining) ? 0 : 1);
                                if (bonusHours > 0)
                                    display += tr(" + %1h bônus").arg(
                                        bonusHours, 0, 'f', bonusHours == std::floor(bonusHours) ? 0 : 1);
                            }
                        }
                        else if (!availableAt.isEmpty()) {
                            const QDateTime activation =
                                QDateTime::fromString(availableAt, Qt::ISODate);
                            if (activation.isValid()) {
                                display += tr(" · ativação %1").arg(
                                    activation.toUTC().date().toString(QStringLiteral("dd/MM")));
                            }
                        }
                        else {
                            // Plano inativo sem data de ativação = expirado/cancelado.
                            // Espelha o status que o site mostra em "Meus produtos".
                            const QString entStatus =
                                entitlement.value(QStringLiteral("status")).toString();
                            if (entStatus == QStringLiteral("grace")) {
                                display += QStringLiteral(" · ") + tr("Em carência");
                            }
                            else if (entStatus == QStringLiteral("canceled")) {
                                display += QStringLiteral(" · ") + tr("Cancelada");
                            }
                            else {
                                display += QStringLiteral(" · ") + tr("Expirada");
                            }
                        }
                        entry.insert(QStringLiteral("display"), display);
                        list.append(entry);
                    }
                    m_Machines = list;
                    m_HasMachine = !list.isEmpty();
                    m_MachinesLoaded = true;

                    // Planos criáveis: entitlements ativos que ainda não têm VM.
                    // É o que faltava — um plano novo (ex.: demo) sem máquina não
                    // aparecia em lugar nenhum e o cliente não conseguia criar a VM
                    // dele. Montamos um rótulo pronto e guardamos o balanceId pra
                    // mandar no create-machine (o backend cria a VM do plano certo).
                    {
                        const QJsonArray creatable =
                            root.value(QStringLiteral("creatable")).toArray();
                        QVariantList plans;
                        plans.reserve(creatable.size());
                        for (const QJsonValue& value : creatable) {
                            const QJsonObject plan = value.toObject();
                            const QString balanceId =
                                plan.value(QStringLiteral("balanceId")).toString();
                            if (balanceId.isEmpty())
                                continue;
                            const QString planName =
                                plan.value(QStringLiteral("planName")).toString();
                            const QString planSlug =
                                plan.value(QStringLiteral("planSlug")).toString();
                            const bool unlimited =
                                plan.value(QStringLiteral("unlimited")).toBool();
                            const double hoursRemaining =
                                plan.value(QStringLiteral("hoursRemaining")).toDouble();
                            QVariantMap entry;
                            entry.insert(QStringLiteral("balanceId"), balanceId);
                            entry.insert(QStringLiteral("planSlug"), planSlug);
                            entry.insert(QStringLiteral("planName"), planName);
                            entry.insert(QStringLiteral("unlimited"), unlimited);
                            entry.insert(QStringLiteral("hoursRemaining"), hoursRemaining);
                            QString label = planName.isEmpty() ? planSlug : planName;
                            if (unlimited) {
                                label += QStringLiteral(" · ") + tr("ilimitado");
                            }
                            else {
                                label += QStringLiteral(" · %1h").arg(
                                    hoursRemaining, 0, 'f',
                                    hoursRemaining == std::floor(hoursRemaining) ? 0 : 1);
                            }
                            entry.insert(QStringLiteral("display"), label);
                            plans.append(entry);
                        }
                        m_CreatablePlans = plans;
                    }

                    // Seleção: com 1 máquina, ela é sempre a escolhida. Com 2+,
                    // mantém a escolha salva se ainda existir; senão limpa pra
                    // o usuário escolher no seletor (backend decide até lá).
                    if (list.size() == 1) {
                        setSelectedMachineId(list.first().toMap().value(QStringLiteral("id")).toString());
                    }
                    else {
                        bool stillExists = false;
                        for (const QVariant& item : list) {
                            if (item.toMap().value(QStringLiteral("id")).toString() == m_SelectedMachineId) {
                                stillExists = true;
                                break;
                            }
                        }
                        if (!stillExists)
                            setSelectedMachineId(list.isEmpty() ? QString() : list.first().toMap().value(QStringLiteral("id")).toString());
                    }
                    emit machinesChanged();
                }
                // Falha ao buscar máquinas não deve travar a UI: fica no estado
                // "ainda não sabemos" (machinesLoaded=false) e tenta de novo no
                // próximo refreshStatus().
            });
}

void LauncherApi::setSelectedMachineId(const QString& id)
{
    if (m_SelectedMachineId == id)
        return;
    m_SelectedMachineId = id;
    ++m_StatusGeneration;
    ++m_ToolGeneration;
    m_Emulators.clear();
    m_InstallingEmulatorId.clear();
    m_EmulatorInstallProgress = -1;
    emit emulatorsChanged();
    emit emulatorInstallProgressChanged();
    m_StatusMachineId.clear();
    m_MachineName.clear();
    m_State = QStringLiteral("idle");
    m_CreationPhase.clear();
    m_QueuePosition = m_QueueTotal = 0;
    m_RemainingMs = 0;
    QSettings settings;
    settings.setValue(QStringLiteral("launcher/selectedMachineId"), id);
    emit machinesChanged();
    emit statusChanged();
    refreshStatus();
}

QString LauncherApi::effectiveMachineId() const
{
    return m_SelectedMachineId.isEmpty() ? m_StatusMachineId : m_SelectedMachineId;
}

void LauncherApi::createMachine(const QString& password, const QString& balanceId)
{
    if (!m_LoggedIn || m_Busy)
        return;
    if (password.size() < 5 || password.size() > 64) {
        setError(QStringLiteral("Senha deve ter entre 5 e 64 caracteres"));
        return;
    }

    setBusy(true);
    setError(QString());
    // Quando o usuário escolhe de qual plano criar (demo, pacote, mensal...),
    // mandamos o balanceId pro backend criar a VM DAQUELE plano. Sem isso o
    // backend pegava "o primeiro plano ativo", o que embaralhava multi-plano.
    QJsonObject payload{{QStringLiteral("password"), password}};
    if (!balanceId.isEmpty())
        payload.insert(QStringLiteral("balanceId"), balanceId);
    request("POST", QStringLiteral("create-machine"),
            payload,
            true,
            [this](int status, const QJsonObject& root) {
                setBusy(false);
                if (status >= 200 && status < 300) {
                    // VM entrando em provisionamento/boot: refresca status (que por sua
                    // vez já re-checa machines) pra UI sair do estado "sem VM".
                    refreshStatus();
                }
                else {
                    setError(errorObject(root).value(QStringLiteral("message")).toString(
                        QStringLiteral("Não foi possível criar sua VM")));
                }
            });
}

void LauncherApi::joinQueue(const QString& machineId)
{
    if (!m_LoggedIn || m_Busy)
        return;

    setBusy(true);
    QJsonObject body{
        {QStringLiteral("requestedHours"), 24},
    };
    // Multi-máquina: entra na fila da VM escolhida no seletor (backend sem
    // machineId assumia a sessão "padrão" e podia abrir a máquina errada).
    const QString targetMachineId = machineId.isEmpty() ? effectiveMachineId() : machineId;
    if (!targetMachineId.isEmpty())
        body.insert(QStringLiteral("machineId"), targetMachineId);
    m_QueueJoinMachineId = targetMachineId;
    m_QueueJoinReply = request("POST", QStringLiteral("queue"),
            body,
            true,
            [this, targetMachineId](int status, const QJsonObject& root) {
                setBusy(false);
                if (status >= 200 && status < 300)
                    emit machineStatusReceived(targetMachineId, root);
                else
                    emit machineRequestFailed(targetMachineId, responseErrorMessage(root,
                        tr("Could not join the queue. Please try again.")),
                        errorObject(root).value(QStringLiteral("code")).toString());
                if (targetMachineId != effectiveMachineId()) { refreshStatus(); return; }
                if (status >= 200 && status < 300)
                    applyStatus(root);
                else
                    setError(responseErrorMessage(root,
                        tr("Could not join the queue. Please try again.")));
            }, false, 30000);
}

void LauncherApi::cancelQueuedAttempt(const QString& machineId, QObject& receiver, std::function<void()> finished)
{
    const QString token = m_AccessToken;
    const quint64 account = m_AuthGeneration;
    QPointer<QObject> scope(&receiver);
    if (token.isEmpty() || machineId.isEmpty()) {
        qWarning("Cannot cancel a queue attempt without its original account and machine");
        QTimer::singleShot(0, &receiver, finished);
        return;
    }
    const auto cleanup = [this, token, account, machineId, scope, finished]() {
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("machineId"), machineId);
        request("DELETE", QStringLiteral("queue?") + query.toString(QUrl::FullyEncoded), {}, false,
                [this, account, machineId, scope, finished](int status, const QJsonObject& root) {
            if (status < 200 || status >= 300)
                qWarning("Could not cancel the original queue attempt");
            if (account == m_AuthGeneration && m_LoggedIn) {
                if (status >= 200 && status < 300) {
                    emit machineStatusReceived(machineId, root);
                    if (machineId == effectiveMachineId()) applyStatus(root);
                }
                else {
                    emit backgroundNotice(tr("Could not cancel the previous queue request. Check your machines."));
                }
            }
            if (scope) finished();
        }, false, 30000, token);
    };
    // Logout clears the UI's busy flag, not the server-side POST. Wait for that
    // specific reply before compensating, and never use the next account's JWT.
    if (m_QueueJoinMachineId == machineId && m_QueueJoinReply && !m_QueueJoinReply->isFinished())
        connect(m_QueueJoinReply, &QNetworkReply::finished, this, cleanup);
    else
        cleanup();
}

void LauncherApi::leaveQueue(const QString& machineId)
{
    if (!m_LoggedIn || m_Busy)
        return;

    setBusy(true);
    QString path = QStringLiteral("queue");
    const QString targetMachineId = machineId.isEmpty() ? effectiveMachineId() : machineId;
    if (!targetMachineId.isEmpty())
        path += QStringLiteral("?machineId=") + targetMachineId;
    request("DELETE", path, QJsonObject(), true,
            [this, targetMachineId](int status, const QJsonObject& root) {
                setBusy(false);
                if (status >= 200 && status < 300)
                    emit machineStatusReceived(targetMachineId, root);
                else if (targetMachineId != effectiveMachineId())
                    emit backgroundNotice(responseErrorMessage(root,
                        tr("Could not cancel the previous queue request. Check your machines.")));
                if (targetMachineId != effectiveMachineId()) { refreshStatus(); return; }
                if (status >= 200 && status < 300)
                    applyStatus(root);
                else
                    setError(responseErrorMessage(root,
                        tr("Could not leave the queue. Check your connection and try again.")));
            }, false, 30000);
}

void LauncherApi::requestConnection(const QString& machineId)
{
    if (!m_LoggedIn || m_Busy)
        return;

    setBusy(true);
    m_ConnectionBusy = true;
    QString path = QStringLiteral("connection");
    const QString targetMachineId = machineId.isEmpty() ? effectiveMachineId() : machineId;
    if (!targetMachineId.isEmpty())
        path += QStringLiteral("?machineId=") + targetMachineId;
    request("GET", path, QJsonObject(), true,
            [this, targetMachineId](int status, const QJsonObject& root) {
                m_ConnectionBusy = false;
                setBusy(false);
                if (status < 200 || status >= 300) {
                    const QString message = responseErrorMessage(root,
                        tr("Could not connect to your machine. Please try again."));
                    // WS9a: o 4º argumento (retryable) não era passado aqui, então
                    // CONNECTION_NOT_READY (espera legítima, ex.: streaming ainda
                    // subindo) sempre caía como erro definitivo. Também não seta
                    // mais o banner de erro permanente (setError) quando é
                    // retryable — quem decide o que mostrar é o SessionOrchestrator,
                    // que vai tentar de novo em vez de desistir na hora.
                    const bool retryable = retryableStatusFailure(status, root, false);
                    emit machineRequestFailed(targetMachineId, message,
                        errorObject(root).value(QStringLiteral("code")).toString(), retryable);
                    if (!retryable) setError(message);
                    return;
                }
                try {
                    const LauncherConnection connection =
                        LauncherJson::parseConnection(QJsonDocument(root).toJson(QJsonDocument::Compact));
                    if (connection.host.isEmpty() || connection.port <= 0)
                        throw std::runtime_error("Connection unavailable");
                    if (connection.maxBitrateKbps > 0) {
                        QSettings settings;
                        settings.setValue(QStringLiteral("launchermaxbitratekbps"),
                                          connection.maxBitrateKbps);
                        settings.setValue(QStringLiteral("launcherrecommendedbitratekbps"),
                                          connection.recommendedBitrateKbps);
                    }
                    const QString address = connection.host + QStringLiteral(":")
                                            + QString::number(connection.port);
                    // Apelido da conta (só preenchido se o dono renomeou) —
                    // vai junto pro PcView aplicar por cima do SCG-VMF.
                    QString name;
                    for (const QVariant& item : m_Machines) {
                        const QVariantMap map = item.toMap();
                        if (map.value(QStringLiteral("id")).toString() == targetMachineId) {
                            name = map.value(QStringLiteral("accountName")).toString();
                            break;
                        }
                    }
                    m_MachineIdByAddress.insert(address, targetMachineId);
                    m_PendingFriendMachineId.clear();
                    emit connectionReady(address, targetMachineId, name);
                }
                catch (const std::exception&) {
                    // Resposta 2xx mas sem host/porta utilizável: mesma espera
                    // transitória de CONNECTION_NOT_READY, só detectada no formato
                    // da resposta em vez de um código de erro — também retryable.
                    emit machineRequestFailed(targetMachineId, tr("Connection is not available yet."), QString(), true);
                }
            }, true);
}

void LauncherApi::ensureMicBridge(const QString& machineId, quint64 account, QObject& receiver,
                                  StreamResponseHandler handler, int remaining)
{
    QPointer<QObject> scope(&receiver);
    QPointer<LauncherApi> owner(this);
    streamRequest(account, "POST", QStringLiteral("mic/ensure"),
                  {{QStringLiteral("machineId"), machineId}, {QStringLiteral("protocol"), 2}}, receiver,
                  [owner, machineId, account, scope, handler, remaining](int status, const QJsonObject& root) {
        if (!scope) return;
        if (status >= 200 && status < 300 && root.value(QStringLiteral("ok")).isBool()
                && !root.value(QStringLiteral("ok")).toBool()
                && root.value(QStringLiteral("state")).toString() == QStringLiteral("installing") && remaining > 1) {
            QTimer::singleShot(2000, scope, [owner, machineId, account, scope, handler, remaining]() {
                if (owner && scope) owner->ensureMicBridge(machineId, account, *scope, handler, remaining - 1);
            });
        } else handler(status, root);
    });
}

LauncherBitrate::Detection LauncherApi::detectBitrate() const
{
    // Teto cacheado da última conexão: só vale quando o backend ainda não classificou a VM.
    QSettings settings;
    return LauncherBitrate::detect(
        m_Machines,
        effectiveMachineId(),
        settings.value(QStringLiteral("launchermaxbitratekbps"), 0).toInt(),
        settings.value(QStringLiteral("launcherrecommendedbitratekbps"), 0).toInt());
}

int LauncherApi::maxBitrateKbps() const
{
    return LauncherBitrate::effectiveMaxKbps(detectBitrate(), bitrateProfile());
}

int LauncherApi::recommendedBitrateKbps() const
{
    return LauncherBitrate::effectiveRecommendedKbps(detectBitrate(), bitrateProfile());
}

int LauncherApi::bitrateProfile() const
{
    QSettings settings;
    return LauncherBitrate::normalizeProfile(
        settings.value(QStringLiteral("launcher/bitrateProfile"), LauncherBitrate::ProfileAuto)
            .toInt());
}

void LauncherApi::setBitrateProfile(int profile)
{
    QSettings settings;
    settings.setValue(QStringLiteral("launcher/bitrateProfile"),
                      LauncherBitrate::normalizeProfile(profile));
}

QVariantMap LauncherApi::bitrateInfo() const
{
    const LauncherBitrate::Detection detection = detectBitrate();
    QVariantMap info;
    info.insert(QStringLiteral("detectedTier"), detection.tier);
    info.insert(QStringLiteral("detectedSource"), detection.source);
    info.insert(QStringLiteral("detectedMaxKbps"), detection.maxKbps);
    info.insert(QStringLiteral("machineName"), detection.machineName);
    info.insert(QStringLiteral("planName"), detection.planName);
    return info;
}

void LauncherApi::endSession()
{
    if (!m_LoggedIn || m_Busy)
        return;

    setBusy(true);
    QJsonObject body;
    if (!effectiveMachineId().isEmpty())
        body.insert(QStringLiteral("machineId"), effectiveMachineId());
    request("POST", QStringLiteral("session/end"), body, true,
            [this](int status, const QJsonObject& root) {
                setBusy(false);
                if (status >= 200 && status < 300) {
                    m_State = QStringLiteral("ending");
                    emit statusChanged();
                }
                else {
                    setError(errorObject(root).value(QStringLiteral("message")).toString());
                }
            });
}

void LauncherApi::submitPairPin(const QString& pin)
{
    if (!m_LoggedIn || pin.size() != 4)
        return;
    // Pareamento na VM de um AMIGO usa a rota friend-aware (valida permissão
    // de acesso no backend). O flag é setado em connectFriendMachine().
    if (!m_PendingFriendMachineId.isEmpty()) {
        sendFriendPairAttempt(m_PendingFriendMachineId, pin, 0, m_ConnectionGeneration);
        return;
    }
    sendPairAttempt(pin, effectiveMachineId(), 0, m_ConnectionGeneration);
}

void LauncherApi::submitPairPinForMachine(const QString& pin, const QString& machineId)
{
    if (!m_LoggedIn || pin.size() != 4 || machineId.isEmpty())
        return;
    sendPairAttempt(pin, machineId, 0, m_ConnectionGeneration);
}

void LauncherApi::cancelConnectionRequests()
{
    ++m_ConnectionGeneration;
    const auto replies = m_ConnectionReplies;
    for (QNetworkReply* reply : replies)
        reply->abort();
    if (m_ConnectionBusy) {
        m_ConnectionBusy = false;
        setBusy(false);
    }
}

void LauncherApi::sendFriendPairAttempt(const QString& machineId, const QString& pin, int attempt, quint64 generation)
{
    if (generation != m_ConnectionGeneration)
        return;
    request("POST", QStringLiteral("friends/machines/") + machineId + QStringLiteral("/pair"),
            QJsonObject{{QStringLiteral("pin"), pin}},
            true,
            [this, machineId, pin, attempt, generation](int status, const QJsonObject& root) {
                if (LauncherJson::pairPinAccepted(status, root)) {
                    return;
                }
                if (attempt < 7) {
                    QTimer::singleShot(500, this, [this, machineId, pin, attempt, generation]() {
                        sendFriendPairAttempt(machineId, pin, attempt + 1, generation);
                    });
                }
                else {
                    const QString message = responseErrorMessage(root, tr("Automatic pairing failed. Please try again."));
                    setError(message);
                    emit machineRequestFailed(machineId, message);
                }
            }, true);
}

void LauncherApi::sendPairAttempt(const QString& pin, const QString& machineId, int attempt, quint64 generation)
{
    if (generation != m_ConnectionGeneration)
        return;
    QJsonObject body{{QStringLiteral("pin"), pin}};
    if (!machineId.isEmpty())
        body.insert(QStringLiteral("machineId"), machineId);
    request("POST", QStringLiteral("pair"),
            body,
            true,
            [this, pin, machineId, attempt, generation](int status, const QJsonObject& root) {
                // Agent acknowledgement stops delivery retries, not the native
                // handshake: only NvPairingManager can confirm pairing.
                if (LauncherJson::pairPinAccepted(status, root)) {
                    return;
                }
                if (attempt < 7) {
                    QTimer::singleShot(500, this, [this, pin, machineId, attempt, generation]() {
                        sendPairAttempt(pin, machineId, attempt + 1, generation);
                    });
                }
                else {
                    const QString message = responseErrorMessage(root, tr("Automatic pairing failed. Please try again."));
                    setError(message);
                    emit machineRequestFailed(machineId, message);
                }
            }, true);
}

void LauncherApi::resetAccountData()
{
    ++m_ToolGeneration;
    m_ManagementTimer.stop();
    m_Management.clear();
    m_ManagementError.clear();
    m_ManagementLoading = m_ManagementBusy = m_NoticesInitialized = false;
    m_SeenNotices.clear();
    for (const QString& id : m_WaitingBoot.keys()) stopObservingMachineStartup(id);
    m_WaitingBoot.clear();
    m_ReadySessionByMachine.clear();
    m_OwnOperations.clear();
    m_PendingFriendMachineId.clear();
    m_PlanLocked = false;
    m_UpcomingPlanName.clear();
    m_UpcomingPlanAvailableAt.clear();
    m_Machines.clear();
    m_SelectedMachineId.clear();
    m_StatusMachineId.clear();
    ++m_StatusGeneration;
    m_HasMachine = false;
    m_MachinesLoaded = false;
}

void LauncherApi::logout()
{
    emit accountChanging();
    ++m_AuthGeneration;
    m_Refreshing = false;
    cancelConnectionRequests();
    m_RefreshTimer.stop();
    m_AccessToken.clear();
    m_RefreshToken.clear();
    m_TempToken.clear();
    m_Email.clear();
    resetAccountData();
    setBusy(false);
    const bool wasLoggedIn = m_LoggedIn;
    m_LoggedIn = false;

    QSettings settings;
    settings.remove(QStringLiteral("auth/refreshToken"));
    settings.remove(QStringLiteral("auth/savedAt"));

    emit emailChanged();
    emit managementChanged();
    if (wasLoggedIn)
        emit loggedInChanged();
    emit statusChanged();
    emit machinesChanged();
}

void LauncherApi::refreshTokens()
{
    // Uma renovação por vez: sem este guard o app disparava DOIS refreshes
    // concorrentes no startup (timer do construtor + poll inicial do LauncherView
    // que tomava 401 por ainda não ter access token), ambos com o MESMO refresh
    // token. O backend rotaciona o token a cada uso e o segundo request caía na
    // detecção de reuso → dispositivo REVOGADO → usuário deslogado logo depois
    // de ativar "lembrar por 30 dias" (e com 2FA, obrigado a logar de novo).
    if (m_Refreshing || m_RefreshToken.isEmpty())
        return;
    m_Refreshing = true;
    const quint64 account = m_AuthGeneration;

    request("POST", QStringLiteral("auth/refresh"),
            QJsonObject{
                {QStringLiteral("refreshToken"), m_RefreshToken},
                {QStringLiteral("deviceId"), deviceId()},
            },
            false,
            [this, account](int status, const QJsonObject& root) {
                if (account != m_AuthGeneration) return;
                m_Refreshing = false;
                if (status >= 200 && status < 300) {
                    if (!m_LoggedIn) {
                        emit accountChanging();
                        ++m_AuthGeneration;
                    }
                    m_AccessToken = root.value(QStringLiteral("accessToken")).toString();
                    m_RefreshToken = root.value(QStringLiteral("refreshToken")).toString();
                    const QJsonObject user = root.value(QStringLiteral("user")).toObject();
                    if (!user.value(QStringLiteral("email")).toString().isEmpty()) {
                        m_Email = user.value(QStringLiteral("email")).toString();
                        emit emailChanged();
                    }
                    const bool wasLoggedIn = m_LoggedIn;
                    m_LoggedIn = true;
                    if (!wasLoggedIn)
                        emit loggedInChanged();

                    if (m_RememberMe) {
                        QSettings settings;
                        settings.setValue(QStringLiteral("auth/refreshToken"), m_RefreshToken);
                        if (!m_Email.isEmpty()) {
                            settings.setValue(QStringLiteral("auth/email"), m_Email);
                            m_SavedEmail = m_Email;
                            emit savedEmailChanged();
                        }
                    }

                    scheduleRefresh(root.value(QStringLiteral("accessTokenExpiresIn")).toInt(900));
                    refreshStatus();
                }
                else if (status == 401) {
                    // Sessão realmente inválida/expirada no servidor: desloga.
                    logout();
                    setError(QStringLiteral("Sua sessão expirou. Entre novamente."));
                }
                else {
                    // Qualquer outra falha é transitória (sem internet no boot do
                    // PC, 5xx, ou 409 = refresh já em voo absorvido pelo backend).
                    // NÃO derruba a sessão local — o refresh token segue válido
                    // no servidor. Antes disto, um simples boot sem Wi-Fi já
                    // apagava o login salvo e forçava login (+2FA) de novo.
                    m_RefreshTimer.start(60000);
                }
            });
}

void LauncherApi::scheduleRefresh(int expiresInSeconds)
{
    const int refreshInMs = qMax(60, expiresInSeconds - 60) * 1000;
    m_RefreshTimer.start(refreshInMs);
}

void LauncherApi::applyStatus(const QJsonObject& root)
{
    try {
        const LauncherStatus status =
            LauncherJson::parseStatus(QJsonDocument(root).toJson(QJsonDocument::Compact));
        m_State = status.state;
        m_QueuePosition = status.queuePosition;
        m_QueueTotal = status.queueTotal;
        m_PlanSlug = status.planSlug;
        m_MachineName = status.machineName;
        m_StatusMachineId = status.machineId;
        m_CreationPhase = status.creationPhase;
        m_Provisoria = status.provisoria;
        m_ProvisoriaOriginalPlan = status.provisoriaOriginalPlan;
        m_HasProvisoria = status.hasProvisoria;
        m_BootTexts = root.value(QStringLiteral("bootTexts")).toObject().toVariantMap();
        const QJsonObject queueObj = root.value(QStringLiteral("queue")).toObject();
        m_QueueBlockedReason = queueObj.value(QStringLiteral("blockedReason")).toString();
        m_BootAttempt = queueObj.value(QStringLiteral("bootAttempt")).toInt();
        m_BootAttemptMax = queueObj.value(QStringLiteral("bootAttemptMax")).toInt();
        m_BootAttemptsExhausted = queueObj.value(QStringLiteral("bootAttemptsExhausted")).toBool();
        m_BootElapsedSeconds = root.value(QStringLiteral("bootElapsedSeconds")).toInt();
        m_RemainingMs = status.remainingMs;
        setError(QString());
        emit statusChanged();
    }
    catch (const std::exception&) {
        setError(QStringLiteral("Resposta inválida da SpaceCloud"));
    }
}

QNetworkReply* LauncherApi::request(
    const QByteArray& method,
    const QString& path,
    const QJsonObject& body,
    bool authenticated,
    ResponseHandler handler,
    bool connectionRequest,
    int timeoutMs,
    const QString& accessToken)
{
    QNetworkRequest request(m_ApiBase.resolved(QUrl(path)));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("User-Agent", "SpaceConnect-Qt/0.1.0");
    if (path.startsWith(QStringLiteral("stream/")))
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    const QString token = accessToken.isNull() ? m_AccessToken : accessToken;
    if ((authenticated || !accessToken.isNull()) && !token.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    request.setTransferTimeout(connectionRequest ? 30000 : timeoutMs);

    QNetworkReply* reply;
    if (method == "GET")
        reply = m_Network.get(request);
    else if (method == "DELETE")
        reply = m_Network.sendCustomRequest(request, "DELETE");
    else if (method == "PUT")
        reply = m_Network.sendCustomRequest(request, "PUT", QJsonDocument(body).toJson(QJsonDocument::Compact));
    else if (method == "PATCH")
        reply = m_Network.sendCustomRequest(request, "PATCH", QJsonDocument(body).toJson(QJsonDocument::Compact));
    else
        reply = m_Network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));

    const quint64 generation = m_ConnectionGeneration;
    const quint64 authGeneration = m_AuthGeneration;
    if (connectionRequest)
        m_ConnectionReplies.insert(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, handler = std::move(handler), connectionRequest, generation, authenticated, authGeneration]() {
        m_ConnectionReplies.remove(reply);
        if ((connectionRequest && generation != m_ConnectionGeneration)
                || (authenticated && authGeneration != m_AuthGeneration)) {
            reply->deleteLater();
            return;
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(reply->isReadable() ? reply->readAll() : QByteArray(), &parseError);
        QJsonObject root;
        if (parseError.error == QJsonParseError::NoError && document.isObject())
            root = document.object();
        if (status == 0) {
            QString code = QStringLiteral("CLIENT_NETWORK_ERROR");
            switch (reply->error()) {
            case QNetworkReply::ConnectionRefusedError:
            case QNetworkReply::RemoteHostClosedError:
            case QNetworkReply::HostNotFoundError:
            case QNetworkReply::TimeoutError:
            case QNetworkReply::TemporaryNetworkFailureError:
            case QNetworkReply::NetworkSessionFailedError:
                code = QStringLiteral("CLIENT_TRANSIENT_NETWORK_ERROR");
                break;
            case QNetworkReply::SslHandshakeFailedError:
                code = QStringLiteral("CLIENT_TLS_ERROR");
                break;
            default:
                break;
            }
            root = {{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}}}};
            if (reply->error() != QNetworkReply::OperationCanceledError)
                qWarning() << "Launcher transport failed:" << code << reply->error();
        }
        handler(status > 0 ? status : 503, root);
        reply->deleteLater();
    });
    return reply;
}

void LauncherApi::uploadFileToVm(const QString& localFilePath)
{
    QString cleanPath = localFilePath;
    if (cleanPath.startsWith("file:///")) {
        cleanPath = QUrl(cleanPath).toLocalFile();
    }
    
    QFile* file = new QFile(cleanPath);
    if (!file->open(QIODevice::ReadOnly)) {
        delete file;
        setError(tr("Não foi possível abrir o arquivo para upload"));
        return;
    }

    setBusy(true);

    QHttpMultiPart* multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart machinePart;
    machinePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                          QVariant(QStringLiteral("form-data; name=\"machineId\"")));
    machinePart.setBody(effectiveMachineId().toUtf8());
    multiPart->append(machinePart);

    QHttpPart filePart;
    QFileInfo fileInfo(cleanPath);
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QVariant(QString("form-data; name=\"file\"; filename=\"%1\"").arg(fileInfo.fileName())));
    filePart.setBodyDevice(file);
    file->setParent(multiPart);
    multiPart->append(filePart);

    // Era /api/user/session/upload (middleware `authenticate`, JWT do SITE) com um
    // token de LAUNCHER (aud 'space-connect') → 401 "User not found" em todo upload.
    // A rota certa é a do launcher, que aceita este token (mesma do app Android).
    QNetworkRequest request(m_ApiBase.resolved(QUrl(QStringLiteral("session/upload"))));
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("User-Agent", "SpaceConnect-Qt/0.1.0");
    if (!m_AccessToken.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + m_AccessToken.toUtf8());

    QNetworkReply* reply = m_Network.post(request, multiPart);
    multiPart->setParent(reply);

    connect(reply, &QNetworkReply::finished, this, [this, reply, fileInfo]() {
        setBusy(false);
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray responseData = reply->readAll();
        QJsonDocument doc = QJsonDocument::fromJson(responseData);
        if (status >= 200 && status < 300) {
            emit fileUploadSucceeded(fileInfo.fileName());
        } else {
            const QJsonValue errorValue = doc.object().value(QStringLiteral("error"));
            QString err = errorValue.isObject()
                    ? errorValue.toObject().value(QStringLiteral("message")).toString()
                    : errorValue.toString();
            setError(err.isEmpty() ? tr("Falha ao transferir arquivo para a VM") : err);
        }
        reply->deleteLater();
    });
}

#if defined(Q_OS_WIN) || defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
namespace {
// Extrai o wav embutido (qrc) pra um arquivo temporário, uma vez por processo.
// PlaySound/paplay não tocam direto de recurso Qt.
QString notifyWavPath()
{
    static QString cached;
    if (!cached.isEmpty())
        return cached;
    QFile res(QStringLiteral(":/sounds/notify.wav"));
    if (!res.open(QIODevice::ReadOnly))
        return QString();
    const QString tmp = QDir::temp().filePath(QStringLiteral("spaceconnect-notify.wav"));
    QFile out(tmp);
    if (!out.open(QIODevice::WriteOnly))
        return QString();
    out.write(res.readAll());
    out.close();
    cached = tmp;
    return cached;
}
}
#endif

bool LauncherApi::sessionNotifyEnabled(const QString& key) const
{
    return QSettings().value(QStringLiteral("sessionNotify/") + key, true).toBool();
}

void LauncherApi::startUsbPassthrough()
{
    if (!m_LoggedIn || m_Busy)
        return;

    setBusy(true);
    setError(QString());
    QJsonObject body;
    if (!effectiveMachineId().isEmpty())
        body.insert(QStringLiteral("machineId"), effectiveMachineId());
    request("POST", QStringLiteral("usb/start"), body, true,
            [this](int status, const QJsonObject& root) {
                setBusy(false);
                if (status < 200 || status >= 300) {
                    setError(errorObject(root).value(QStringLiteral("message")).toString(
                        QStringLiteral("Não foi possível abrir o USB passthrough")));
                    return;
                }

                const QString host = root.value(QStringLiteral("host")).toString();
                const int port = root.value(QStringLiteral("port")).toInt();
                const QString token = root.value(QStringLiteral("token")).toString();
                const QString machineName = root.value(QStringLiteral("machineName")).toString();

                // Helper instalado? (estilo AppData — %LOCALAPPDATA%\SpaceUSB\SpaceUSB.exe)
#if defined(Q_OS_WIN)
                const QString helper =
                    QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath(QStringLiteral("SpaceUSB/SpaceUSB.exe"));
#else
                const QString helper =
                    QDir::home().filePath(QStringLiteral(".local/share/SpaceUSB/SpaceUSB"));
#endif
                if (!QFile::exists(helper)) {
                    emit usbHelperMissing();
                    return;
                }

                QProcess::startDetached(helper, {
                    QStringLiteral("--host"), host,
                    QStringLiteral("--port"), QString::number(port),
                    QStringLiteral("--token"), token,
                });
                emit usbSessionStarted(machineName);
            });
}

void LauncherApi::playNotifySound()
{
    // Sem Qt Multimedia de propósito: o build legado (Win7/8) usa Qt 5.15 sem o
    // módulo, e adicionar "QT += multimedia" quebrava as 3 pernas do CI.
    // PlaySound (winmm) existe em todo Windows; no Linux tenta paplay/aplay.
    const QString wav = notifyWavPath();
    if (wav.isEmpty())
        return;
#if defined(Q_OS_WIN)
    PlaySoundW(reinterpret_cast<LPCWSTR>(wav.utf16()), nullptr, SND_FILENAME | SND_ASYNC);
#elif defined(Q_OS_LINUX)
    const QString paplay = QStandardPaths::findExecutable(QStringLiteral("paplay"));
    if (!paplay.isEmpty()) {
        QProcess::startDetached(paplay, {wav});
        return;
    }
    const QString aplay = QStandardPaths::findExecutable(QStringLiteral("aplay"));
    if (!aplay.isEmpty())
        QProcess::startDetached(aplay, {wav});
#elif defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("/usr/bin/afplay"), {wav});
#endif
}

void LauncherApi::scanForUnreportedCrashDumps()
{
    // WS9c: main.cpp grava "SpaceConnect-<epoch>.dmp" em Path::getLogDir()
    // (Windows) quando uma exceção escapa sem catch - até aqui nada lia esse
    // arquivo de volta, então o único sinal que chegava no suporte era o texto
    // livre que o cliente digitava (se digitasse). Aqui só listamos nome + hora
    // de modificação e comparamos com o que já foi anexado antes (QSettings) -
    // nunca abrimos/lemos o conteúdo binário do dump em si.
    const QDir logDir(Path::getLogDir());
    const QFileInfoList dumpFiles = logDir.entryInfoList(
        QStringList() << QStringLiteral("SpaceConnect-*.dmp"), QDir::Files);
    if (dumpFiles.isEmpty())
        return;

    QSettings settings;
    QSet<QString> alreadyReported;
    for (const QString& name : settings.value(QStringLiteral("crashReport/reportedDumps")).toStringList())
        alreadyReported.insert(name);

    for (const QFileInfo& info : dumpFiles) {
        if (alreadyReported.contains(info.fileName()))
            continue;
        QVariantMap entry;
        entry.insert(QStringLiteral("fileName"), info.fileName());
        entry.insert(QStringLiteral("detectedAt"), info.lastModified().toString(Qt::ISODate));
        m_PendingCrashDumps.append(entry);
    }

    if (!m_PendingCrashDumps.isEmpty())
        qWarning() << "Found" << m_PendingCrashDumps.size() << "unreported crash dump(s) in" << logDir.absolutePath();
}

QString LauncherApi::pendingCrashReportTimestamp() const
{
    QDateTime newest;
    for (const QVariant& entry : m_PendingCrashDumps) {
        const QDateTime when = QDateTime::fromString(
            entry.toMap().value(QStringLiteral("detectedAt")).toString(), Qt::ISODate);
        if (when.isValid() && (!newest.isValid() || when > newest))
            newest = when;
    }
    return newest.isValid() ? newest.toString(QStringLiteral("dd/MM/yyyy HH:mm")) : QString();
}

QString LauncherApi::pendingCrashDumpsSummary() const
{
    if (m_PendingCrashDumps.isEmpty())
        return QString();

    QStringList parts;
    for (const QVariant& entry : m_PendingCrashDumps) {
        const QVariantMap map = entry.toMap();
        const QString fileName = map.value(QStringLiteral("fileName")).toString();
        const QDateTime when = QDateTime::fromString(
            map.value(QStringLiteral("detectedAt")).toString(), Qt::ISODate);
        parts.append(fileName + QStringLiteral(" (")
            + (when.isValid() ? when.toString(QStringLiteral("dd/MM/yyyy HH:mm")) : QStringLiteral("?"))
            + QStringLiteral(")"));
    }
    return parts.join(QStringLiteral("; "));
}

void LauncherApi::markPendingCrashDumpsReported()
{
    if (m_PendingCrashDumps.isEmpty())
        return;

    QStringList fileNames;
    for (const QVariant& entry : m_PendingCrashDumps) {
        const QString fileName = entry.toMap().value(QStringLiteral("fileName")).toString();
        if (!fileName.isEmpty())
            fileNames.append(fileName);
    }

    QSettings settings;
    QStringList alreadyReported = settings.value(QStringLiteral("crashReport/reportedDumps")).toStringList();
    for (const QString& fileName : fileNames) {
        if (!alreadyReported.contains(fileName))
            alreadyReported.append(fileName);
    }
    settings.setValue(QStringLiteral("crashReport/reportedDumps"), alreadyReported);

    m_PendingCrashDumps.clear();
    emit pendingCrashReportChanged();
}

void LauncherApi::reportBug(const QString& description, const QString& emailHint)
{
    const QString trimmed = description.trimmed();
    if (trimmed.size() < 10) {
        emit bugReportFinished(false, tr("Descreva o problema em pelo menos 10 caracteres."));
        return;
    }

    // WS9c: se existir .dmp local ainda não reportado, inclui um resumo
    // (nome+hora) no contexto - vira um sinal rastreável na página "Bugs app"
    // mesmo que este relato seja sobre outra coisa. Só marca como reportado lá
    // embaixo, DEPOIS de confirmar que o envio deu certo (uma falha de rede não
    // pode fazer esse sinal sumir silenciosamente).
    const QString crashDumpInfo = pendingCrashDumpsSummary();

    QJsonObject context{
        {QStringLiteral("state"), m_State},
        {QStringLiteral("queuePosition"), m_QueuePosition},
        {QStringLiteral("queueTotal"), m_QueueTotal},
        {QStringLiteral("planSlug"), m_PlanSlug},
        {QStringLiteral("machineName"), m_MachineName},
        {QStringLiteral("creationPhase"), m_CreationPhase},
        {QStringLiteral("loggedIn"), m_LoggedIn},
    };
    if (!crashDumpInfo.isEmpty()) {
        context.insert(QStringLiteral("crashDumpDetected"), true);
        context.insert(QStringLiteral("crashDumpInfo"), crashDumpInfo.left(200));
    }

    QJsonObject body{
        {QStringLiteral("description"), trimmed.left(4000)},
        {QStringLiteral("app"), platformName()},
        {QStringLiteral("appVersion"), QCoreApplication::applicationVersion()},
        {QStringLiteral("osVersion"), QSysInfo::prettyProductName()
            + QStringLiteral(" (") + QSysInfo::currentCpuArchitecture() + QStringLiteral(")")},
        {QStringLiteral("deviceModel"), QSysInfo::machineHostName()},
        {QStringLiteral("deviceId"), deviceId()},
        // Contexto pra entender COMO o bug aconteceu (visto na página "Bugs app").
        {QStringLiteral("context"), context},
    };
    if (!emailHint.trimmed().isEmpty())
        body.insert(QStringLiteral("email"), emailHint.trimmed());

    // Autenticado quando há sessão — o backend amarra o relato à conta. Sem
    // sessão (bug na própria tela de login), segue anônimo com o e-mail digitado.
    request("POST", QStringLiteral("bug-report"), body, !m_AccessToken.isEmpty(),
            [this](int status, const QJsonObject& root) {
                if (status >= 200 && status < 300) {
                    markPendingCrashDumpsReported();
                    emit bugReportFinished(true, tr("Relato enviado. Obrigado por avisar!"));
                }
                else {
                    emit bugReportFinished(false,
                        errorObject(root).value(QStringLiteral("message")).toString(
                            tr("Não foi possível enviar o relato. Tente novamente.")));
                }
            });
}

// ── Amigos (beta) ────────────────────────────────────────────────────────────

void LauncherApi::refreshFriends()
{
    if (!m_LoggedIn)
        return;
    request("GET", QStringLiteral("friends"), QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
                if (status < 200 || status >= 300) return;
                m_Friends = root.value(QStringLiteral("friends")).toArray().toVariantList();
                m_Incoming = root.value(QStringLiteral("incoming")).toArray().toVariantList();
                m_Outgoing = root.value(QStringLiteral("outgoing")).toArray().toVariantList();
                const QJsonObject me = root.value(QStringLiteral("me")).toObject();
                m_MyProfile = me.toVariantMap();
                m_MyUsername = me.value(QStringLiteral("username")).toString();
                m_MyMachines = root.value(QStringLiteral("myMachines")).toArray().toVariantList();
                emit friendsChanged();
            });
    request("GET", QStringLiteral("friends/machines"), QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
                if (status < 200 || status >= 300) return;
                m_FriendMachines = root.value(QStringLiteral("machines")).toArray().toVariantList();
                emit friendsChanged();
            });
}

void LauncherApi::searchFriend(const QString& username)
{
    if (!m_LoggedIn)
        return;
    const QString normalized = username.trimmed().toLower();
    if (normalized.length() < 3)
        return;

    request("GET",
            QStringLiteral("friends/search?u=") + QString::fromUtf8(QUrl::toPercentEncoding(normalized)),
            QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
                if (status >= 200 && status < 300) {
                    m_FriendSearchResult = root.toVariantMap();
                    emit friendSearchChanged();
                }
                else {
                    clearFriendSearch();
                    emit friendActionResult(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não foi possível encontrar esse usuário")));
                }
            });
}

void LauncherApi::clearFriendSearch()
{
    if (m_FriendSearchResult.isEmpty())
        return;
    m_FriendSearchResult.clear();
    emit friendSearchChanged();
}

void LauncherApi::setFriendRequestSettings(bool enabled)
{
    request("PATCH", QStringLiteral("friends/settings"),
            QJsonObject{{QStringLiteral("acceptFriendRequests"), enabled}}, true,
            [this, enabled](int status, const QJsonObject& root) {
                if (status >= 200 && status < 300) {
                    emit friendActionResult(true, enabled
                        ? tr("Você voltou a receber pedidos de amizade")
                        : tr("Novos pedidos de amizade foram bloqueados"));
                    refreshFriends();
                }
                else {
                    emit friendActionResult(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não foi possível atualizar os pedidos de amizade")));
                }
            });
}

void LauncherApi::addFriend(const QString& username)
{
    if (!m_LoggedIn) return;
    request("POST", QStringLiteral("friends/add"),
            QJsonObject{{QStringLiteral("username"), username.trimmed()}},
            true,
            [this](int status, const QJsonObject& root) {
                if (status >= 200 && status < 300) {
                    const bool accepted = root.value(QStringLiteral("status")).toString() == QStringLiteral("accepted");
                    clearFriendSearch();
                    emit friendActionResult(true, accepted
                        ? tr("Vocês já são amigos! (pedido mútuo aceito)")
                        : tr("Pedido de amizade enviado!"));
                    refreshFriends();
                } else {
                    emit friendActionResult(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não foi possível adicionar")));
                }
            });
}

void LauncherApi::acceptFriendRequest(const QString& requestId)
{
    request("POST", QStringLiteral("friends/requests/") + requestId + QStringLiteral("/accept"),
            QJsonObject(), true,
            [this](int status, const QJsonObject&) {
                if (status >= 200 && status < 300) refreshFriends();
            });
}

void LauncherApi::declineFriendRequest(const QString& requestId)
{
    request("POST", QStringLiteral("friends/requests/") + requestId + QStringLiteral("/decline"),
            QJsonObject(), true,
            [this](int status, const QJsonObject&) {
                if (status >= 200 && status < 300) refreshFriends();
            });
}

void LauncherApi::removeFriend(const QString& friendId)
{
    request("DELETE", QStringLiteral("friends/") + friendId, QJsonObject(), true,
            [this](int status, const QJsonObject&) {
                if (status >= 200 && status < 300) refreshFriends();
            });
}

// ── Emuladores ──────────────────────────────────────────────────────────────
// Catalogo vem do backend (o que está habilitado no admin aparece aqui) e o
// status (instalado ou não) vem da VM do usuário via guest agent — sem versao
// nova do agent Windows. Instalar baixa o bundle oficial do CDN e extrai em
// C:\SpaceCloud\Emulators\<id> (backend faz tudo via qemu guest agent).

void LauncherApi::refreshEmulators()
{
    if (!m_LoggedIn)
        return;
    const QString machineId = effectiveMachineId();
    const quint64 generation = m_ToolGeneration;
    request("GET", QStringLiteral("emulators"), QJsonObject(), true,
            [this, machineId, generation](int status, const QJsonObject& root) {
                if (generation != m_ToolGeneration || status < 200 || status >= 300) return;
                const QVariantList catalog = root.value(QStringLiteral("emulators")).toArray().toVariantList();
                // Tenta enriquecer com o status (instalado?) — se falhar (VM off)
                // mostra o catálogo mesmo assim com installed=false.
                request("GET", QStringLiteral("emulators/status?machineId=") + machineId, QJsonObject(), true,
                        [this, catalog, generation](int stStatus, const QJsonObject& stRoot) {
                            if (generation != m_ToolGeneration) return;
                            QMap<QString, bool> installed;
                            if (stStatus >= 200 && stStatus < 300) {
                                for (const auto& v : stRoot.value(QStringLiteral("status")).toArray()) {
                                    const auto o = v.toObject();
                                    installed[o.value(QStringLiteral("id")).toString()] = o.value(QStringLiteral("installed")).toBool();
                                }
                            }
                            QVariantList out;
                            for (const auto& v : catalog) {
                                auto m = v.toMap();
                                m[QStringLiteral("installed")] = installed.value(m.value(QStringLiteral("id")).toString(), false);
                                out.append(m);
                            }
                            m_Emulators = out;
                            emit emulatorsChanged();
                        });
            });
}

void LauncherApi::installEmulator(const QString& emulatorId)
{
    if (!m_LoggedIn) return;
    if (!m_InstallingEmulatorId.isEmpty()) return; // um install por vez
    // NÃO usa o busy global — o usuário pode continuar usando o app (e entrar
    // na VM) enquanto baixa. O estado do install é próprio, por emulador.
    m_InstallingEmulatorId = emulatorId;
    m_EmulatorInstallProgress = 0;
    emit emulatorInstallProgressChanged();
    const QString machineId = effectiveMachineId();
    const quint64 generation = m_ToolGeneration;
    request("POST", QStringLiteral("emulators/") + emulatorId + QStringLiteral("/install"),
            QJsonObject{{QStringLiteral("machineId"), machineId}}, true,
            [this, emulatorId, machineId, generation](int status, const QJsonObject& root) {
                if (generation != m_ToolGeneration) return;
                if (status >= 200 && status < 300) {
                    // O install é assíncrono no backend (download grande — o
                    // Cloudflare mataria a request em ~100s). Faz polling até
                    // done/failed (máx ~8min).
                    pollEmulatorInstall(emulatorId, machineId, generation, 0);
                } else {
                    m_InstallingEmulatorId.clear();
                    m_EmulatorInstallProgress = -1;
                    emit emulatorInstallProgressChanged();
                    emit emulatorActionResult(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não consegui instalar (a VM precisa estar ligada).")));
                }
            });
}

void LauncherApi::pollEmulatorInstall(const QString& emulatorId, const QString& machineId, quint64 generation, int attempt)
{
    if (!m_LoggedIn || generation != m_ToolGeneration) return;
    if (attempt > 240) { // 240 x 2s = ~8min
        m_InstallingEmulatorId.clear();
        m_EmulatorInstallProgress = -1;
        emit emulatorInstallProgressChanged();
        emit emulatorActionResult(false, tr("Instalação demorou demais — verifique se abriu na VM e tente de novo."));
        return;
    }
    request("GET", QStringLiteral("emulators/install-status?emulator=") + emulatorId + QStringLiteral("&machineId=") + machineId,
            QJsonObject(), true,
            [this, emulatorId, machineId, generation, attempt](int status, const QJsonObject& root) {
                if (generation != m_ToolGeneration) return;
                if (status >= 400 && status < 500) {
                    m_InstallingEmulatorId.clear();
                    m_EmulatorInstallProgress = -1;
                    emit emulatorInstallProgressChanged();
                    emit emulatorActionResult(false, responseErrorMessage(root, tr("Falha ao consultar a instalação nesta máquina.")));
                    return;
                }
                const QString state = root.value(QStringLiteral("state")).toString();
                if (state == QStringLiteral("done")) {
                    m_InstallingEmulatorId.clear();
                    m_EmulatorInstallProgress = 100;
                    emit emulatorInstallProgressChanged();
                    emit emulatorActionResult(true, tr("Emulador instalado! Pode abrir."));
                    refreshEmulators();
                    return;
                }
                if (state == QStringLiteral("failed")) {
                    m_InstallingEmulatorId.clear();
                    m_EmulatorInstallProgress = -1;
                    emit emulatorInstallProgressChanged();
                    emit emulatorActionResult(false, root.value(QStringLiteral("message")).toString(tr("Falha ao instalar.")));
                    return;
                }
                // "none" por muito tempo = o job sumiu do backend (ex.: API
                // reiniciou no meio). Antes isso ficava em loop pra sempre —
                // agora falha claro depois de ~30s sem o job existir.
                if (state == QStringLiteral("none") && attempt > 15) {
                    m_InstallingEmulatorId.clear();
                    m_EmulatorInstallProgress = -1;
                    emit emulatorInstallProgressChanged();
                    emit emulatorActionResult(false, tr("A instalação se perdeu no servidor. Toque em Instalar de novo."));
                    return;
                }
                // Progresso real do download (0-85%) vindo do backend
                if (root.contains(QStringLiteral("progress")) && !root.value(QStringLiteral("progress")).isNull()) {
                    int p = root.value(QStringLiteral("progress")).toInt(-1);
                    if (p >= 0 && p != m_EmulatorInstallProgress) {
                        m_EmulatorInstallProgress = p;
                        emit emulatorInstallProgressChanged();
                    }
                }
                // running / none → continua polling
                QTimer::singleShot(2000, this, [this, emulatorId, machineId, generation, attempt]() {
                    pollEmulatorInstall(emulatorId, machineId, generation, attempt + 1);
                });
            });
}

void LauncherApi::launchEmulator(const QString& emulatorId)
{
    if (!m_LoggedIn) return;
    setBusy(true);
    const QString machineId = effectiveMachineId();
    const quint64 generation = m_ToolGeneration;
    request("POST", QStringLiteral("emulators/") + emulatorId + QStringLiteral("/launch"),
            QJsonObject{{QStringLiteral("machineId"), machineId}}, true,
            [this, generation](int status, const QJsonObject& root) {
                setBusy(false);
                if (generation != m_ToolGeneration) return;
                if (status >= 200 && status < 300) {
                    emit emulatorActionResult(true, root.value(QStringLiteral("message")).toString(tr("Emulador aberto na sua máquina!")));
                } else {
                    emit emulatorActionResult(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não consegui abrir o emulador.")));
                }
            });
}

void LauncherApi::setFriendPermissions(const QString& friendId, bool showMachine, bool allowConnect)
{
    setFriendMachinePermission(friendId, QString(), showMachine, allowConnect);
}

void LauncherApi::setFriendMachinePermission(const QString& friendId, const QString& machineId, bool showMachine, bool allowConnect)
{
    QJsonObject body{
        {QStringLiteral("showMachine"), showMachine},
        {QStringLiteral("allowConnect"), allowConnect},
    };
    if (!machineId.isEmpty())
        body.insert(QStringLiteral("machineId"), machineId);
    request("PUT", QStringLiteral("friends/") + friendId + QStringLiteral("/permissions"),
            body, true,
            [this](int status, const QJsonObject& root) {
                if (status >= 200 && status < 300) {
                    refreshFriends();
                } else {
                    emit friendActionResult(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não foi possível salvar as permissões")));
                }
            });
}

void LauncherApi::connectFriendMachine(const QString& machineId)
{
    if (!m_LoggedIn || m_Busy) return;
    setBusy(true);
    request("GET", QStringLiteral("friends/machines/") + machineId + QStringLiteral("/connection"),
            QJsonObject(), true,
            [this, machineId](int status, const QJsonObject& root) {
                setBusy(false);
                if (status < 200 || status >= 300) {
                    emit friendActionResult(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não foi possível conectar na máquina do seu amigo")));
                    return;
                }
                try {
                    const LauncherConnection connection =
                        LauncherJson::parseConnection(QJsonDocument(root).toJson(QJsonDocument::Compact));
                    if (connection.host.isEmpty() || connection.port <= 0)
                        throw std::runtime_error("Connection unavailable");
                    // O PIN do pareamento vai pra rota friend-aware enquanto esta
                    // conexão estiver em curso.
                    m_PendingFriendMachineId = machineId;
                    const QString address = connection.host + QStringLiteral(":")
                                            + QString::number(connection.port);
                    // Apelido que o DONO deu à VM (vem do /friends/machines,
                    // null quando é o slug interno) — o PcView aplica por cima
                    // do hostname do Apollo (SCG-VMF).
                    QString name;
                    for (const QVariant& item : m_FriendMachines) {
                        const QVariantMap map = item.toMap();
                        if (map.value(QStringLiteral("machineId")).toString() == machineId) {
                            name = map.value(QStringLiteral("accountName")).toString();
                            break;
                        }
                    }
                    m_MachineIdByAddress.insert(address, machineId);
                    emit connectionReady(address, machineId, name);
                }
                catch (const std::exception&) {
                    emit friendActionResult(false, tr("Conexão ainda não disponível na máquina do seu amigo"));
                }
            });
}

void LauncherApi::setDisplayMode(const QString& machineId, const QString& mode)
{
    if (!m_LoggedIn || machineId.isEmpty()) return;
    // Contrato do backend: só "standard" ou "performance".
    const QString target = mode == QStringLiteral("performance")
        ? QStringLiteral("performance")
        : QStringLiteral("standard");
    const quint64 authGeneration = m_AuthGeneration;
    request("POST", QStringLiteral("machines/") + machineId + QStringLiteral("/display-mode"),
            QJsonObject{{QStringLiteral("mode"), target}}, true,
            [this, machineId, target, authGeneration](int status, const QJsonObject& root) {
                if (!m_LoggedIn || authGeneration != m_AuthGeneration) return;
                if (status < 200 || status >= 300) {
                    emit displayModeFinished(false, machineId, QString(),
                        errorObject(root).value(QStringLiteral("message")).toString(
                            tr("Não foi possível mudar o modo de vídeo. Tente de novo.")));
                    return;
                }
                const QString applied = root.value(QStringLiteral("displayMode")).toString(target);
                // Atualiza a lista em memória pra o card refletir na hora.
                for (int i = 0; i < m_Machines.size(); i++) {
                    QVariantMap map = m_Machines[i].toMap();
                    if (map.value(QStringLiteral("id")).toString() == machineId) {
                        map.insert(QStringLiteral("displayMode"), applied);
                        m_Machines[i] = map;
                        emit machinesChanged();
                        break;
                    }
                }
                emit displayModeFinished(true, machineId, applied, QString());
            });
}

void LauncherApi::renameMachine(const QString& machineId, const QString& name)
{
    const QString trimmed = name.trimmed().left(60);
    if (!m_LoggedIn || machineId.isEmpty() || trimmed.isEmpty()) return;
    request("PATCH", QStringLiteral("machines/") + machineId + QStringLiteral("/name"),
            QJsonObject{{QStringLiteral("name"), trimmed}}, true,
            [this, machineId, trimmed](int status, const QJsonObject&) {
                if (status < 200 || status >= 300) return; // VM de amigo etc. — fica só local
                // Atualiza a lista em memória pra Launcher/seletor refletirem na hora.
                for (int i = 0; i < m_Machines.size(); i++) {
                    QVariantMap map = m_Machines[i].toMap();
                    if (map.value(QStringLiteral("id")).toString() == machineId) {
                        map.insert(QStringLiteral("name"), trimmed);
                        map.insert(QStringLiteral("accountName"), trimmed);
                        m_Machines[i] = map;
                        emit machinesChanged();
                        break;
                    }
                }
            });
}

void LauncherApi::setMachinePassword(const QString& machineId, const QString& password)
{
    if (!m_LoggedIn || machineId.isEmpty()) return;
    const quint64 generation = ++m_MachinePasswordGeneration;
    const quint64 authGeneration = m_AuthGeneration;
    // Validação local espelhando o backend: 6-32 chars, ASCII imprimível sem espaços.
    static const QRegularExpression pwRe(QStringLiteral("^[\\x21-\\x7E]+$"));
    if (password.length() < 6 || password.length() > 32 || !pwRe.match(password).hasMatch()) {
        emit machinePasswordFinished(false, tr("Use de 6 a 32 caracteres, sem espaços ou acentos."), QString(), machineId);
        return;
    }
    request("POST", QStringLiteral("machines/") + machineId + QStringLiteral("/set-password"),
            QJsonObject{{QStringLiteral("password"), password}}, true,
            [this, machineId, generation, authGeneration](int status, const QJsonObject& root) {
                if (!m_LoggedIn || generation != m_MachinePasswordGeneration || authGeneration != m_AuthGeneration) return;
                if (status >= 200 && status < 300) {
                    const QString applied = root.value(QStringLiteral("applied")).toString();
                    const QString msg = applied == QStringLiteral("on_boot")
                        ? tr("Senha salva para o próximo início do Windows.")
                        : tr("Senha salva e aplicação solicitada. A confirmação do Windows ainda está pendente.");
                    emit machinePasswordFinished(true, msg, applied, machineId);
                } else {
                    emit machinePasswordFinished(false,
                        errorObject(root).value(QStringLiteral("message")).toString(
                            tr("Não foi possível trocar a senha. Tente de novo.")),
                        QString(), machineId);
                }
            });
}

QString LauncherApi::machineIdForAddress(const QString& address) const
{
    const QString exact = m_MachineIdByAddress.value(address);
    if (!exact.isEmpty())
        return exact;
    // Fallback por host: o endereço salvo no computador pode divergir do
    // "host:port" do /connection (activeAddress x remoteAddress, porta default).
    const QString host = address.section(QLatin1Char(':'), 0, 0);
    if (host.isEmpty())
        return QString();
    for (auto it = m_MachineIdByAddress.constBegin(); it != m_MachineIdByAddress.constEnd(); ++it) {
        if (it.key().section(QLatin1Char(':'), 0, 0) == host)
            return it.value();
    }
    return QString();
}

void LauncherApi::setUsername(const QString& username)
{
    request("PUT", QStringLiteral("friends/username"),
            QJsonObject{{QStringLiteral("username"), username.trimmed().toLower()}},
            true,
            [this](int status, const QJsonObject& root) {
                if (status >= 200 && status < 300) {
                    emit friendActionResult(true, tr("Username salvo!"));
                } else {
                    emit friendActionResult(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não foi possível salvar o username")));
                }
            });
}

void LauncherApi::checkUsername(const QString& username)
{
    request("GET", QStringLiteral("friends/username/availability?u=") + QUrl::toPercentEncoding(username.trimmed().toLower()),
            QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
                if (status >= 200 && status < 300) {
                    emit usernameCheckResult(root.value(QStringLiteral("available")).toBool(),
                                             root.value(QStringLiteral("reason")).toString());
                }
            });
}

void LauncherApi::setBusy(bool busy)
{
    if (m_Busy == busy)
        return;
    m_Busy = busy;
    emit busyChanged();
}

void LauncherApi::setError(const QString& message)
{
    if (m_ErrorMessage == message)
        return;
    m_ErrorMessage = message;
    emit errorMessageChanged();
}

QString LauncherApi::deviceId() const
{
    QSettings settings;
    QString id = settings.value(QStringLiteral("launcher/deviceId")).toString();
    if (id.isEmpty()) {
        id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        settings.setValue(QStringLiteral("launcher/deviceId"), id);
    }
    return id;
}

QString LauncherApi::platformName()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#else
    return QStringLiteral("linux");
#endif
}

void LauncherApi::refreshDownloads()
{
    if (!m_LoggedIn)
        return;
    request("GET", QStringLiteral("downloads"), QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
                if (status < 200 || status >= 300) return;
                m_Downloads = root.value(QStringLiteral("downloads")).toArray().toVariantList();
                emit downloadsChanged();
            });
    refreshGpuLicenseStatus();
}

void LauncherApi::refreshGpuLicenseStatus()
{
    if (!m_LoggedIn)
        return;
    request("GET", QStringLiteral("gpu/license/status"), QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
                if (status < 200 || status >= 300) return;
                const bool avail = root.value(QStringLiteral("available")).toBool();
                if (avail != m_GpuLicenseAvailable) {
                    m_GpuLicenseAvailable = avail;
                    emit gpuLicenseStatusChanged();
                }
            });
}

void LauncherApi::applyGpuLicense()
{
    if (!m_LoggedIn)
        return;
    const quint64 generation = m_ToolGeneration;
    request("POST", QStringLiteral("gpu/license/apply"),
            QJsonObject{{QStringLiteral("machineId"), effectiveMachineId()}}, true,
            [this, generation](int status, const QJsonObject& root) {
                if (generation != m_ToolGeneration) return;
                const bool ok = root.value(QStringLiteral("ok")).toBool() && status >= 200 && status < 300;
                QString msg = root.value(QStringLiteral("message")).toString();
                if (msg.isEmpty())
                    msg = ok ? tr("Licença aplicada na sua máquina!") : tr("Não consegui aplicar a licença agora.");
                emit gpuLicenseApplied(ok, msg);
            });
}

void LauncherApi::downloadItem(const QString& id, const QString& url, const QString& name, const QString& kind)
{
    Q_UNUSED(url);
    if (kind == QStringLiteral("link")) {
        QDesktopServices::openUrl(QUrl(url));
        emit downloadItemFinished(true, tr("Link aberto no navegador."));
        return;
    }

    // Arquivo: a VM baixa direto da URL pra pasta Downloads DELA (não pro PC
    // local — o bug era baixar um driver de 750MB pro PC em vez da máquina em
    // nuvem onde ele é usado). O backend dispara o job na VM; o app faz
    // polling no status pra barra de progresso.
    if (!m_LoggedIn) return;
    const QString machineId = effectiveMachineId();
    const quint64 generation = m_ToolGeneration;
    request("POST", QStringLiteral("downloads/%1/to-vm").arg(id),
            QJsonObject{{QStringLiteral("machineId"), machineId}}, true,
            [this, id, name, machineId, generation](int status, const QJsonObject& root) {
                if (generation != m_ToolGeneration) return;
                if (status < 200 || status >= 300) {
                    const QString msg = root.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
                    emit downloadItemFinished(false, msg.isEmpty() ? tr("Não consegui baixar na máquina.") : msg);
                    return;
                }
                emit downloadItemProgress(0);
                pollVmDownload(id, name, machineId, generation, 0);
            });
}

void LauncherApi::pollVmDownload(const QString& itemId, const QString& name, const QString& machineId, quint64 generation, int attempt)
{
    if (!m_LoggedIn || generation != m_ToolGeneration) return;
    if (attempt > 600) { // ~30min de polling (3s cada)
        emit downloadItemFinished(false, tr("O download demorou demais. Verifique a pasta Downloads da máquina."));
        return;
    }
    QTimer::singleShot(3000, this, [this, itemId, name, machineId, generation, attempt]() {
        if (!m_LoggedIn || generation != m_ToolGeneration) return;
        request("GET", QStringLiteral("downloads/%1/to-vm/status?machineId=%2").arg(itemId, machineId), QJsonObject(), true,
                [this, itemId, name, machineId, generation, attempt](int status, const QJsonObject& root) {
                    if (generation != m_ToolGeneration) return;
                    if (status >= 400 && status < 500) {
                        emit downloadItemFinished(false, responseErrorMessage(root, tr("Falha ao consultar o download nesta máquina.")));
                        return;
                    }
                    if (status < 200 || status >= 300) { pollVmDownload(itemId, name, machineId, generation, attempt + 1); return; }
                    const QString state = root.value(QStringLiteral("state")).toString();
                    if (state == QStringLiteral("running")) {
                        const int p = root.value(QStringLiteral("progress")).toInt(-1);
                        if (p >= 0) emit downloadItemProgress(p);
                        pollVmDownload(itemId, name, machineId, generation, attempt + 1);
                    } else if (state == QStringLiteral("done")) {
                        emit downloadItemProgress(100);
                        emit downloadItemFinished(true, tr("%1 baixado pra pasta Downloads da sua máquina.").arg(name));
                    } else if (state == QStringLiteral("failed")) {
                        const QString msg = root.value(QStringLiteral("message")).toString();
                        emit downloadItemFinished(false, msg.isEmpty() ? tr("O download falhou na máquina.") : msg);
                    } else {
                        // none — o backend reiniciou no meio; trata como falha recuperável
                        emit downloadItemFinished(false, tr("O download se perdeu. Toque em Baixar de novo."));
                    }
                });
    });
}

QString LauncherApi::newOperationRequestId() const
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool LauncherApi::queueJoinPending(const QString& machineId) const
{
    return m_QueueJoinMachineId == machineId && m_QueueJoinReply && !m_QueueJoinReply->isFinished();
}

bool LauncherApi::observeMachineStartup(const QString& machineId, quint64 account)
{
    if (!m_LoggedIn || account != m_AuthGeneration || machineId.isEmpty() ||
            !sessionNotifyEnabled(QStringLiteral("notifyOnReady")))
        return false;
    if (!m_WaitingBoot.contains(machineId) || m_WaitingBoot.value(machineId).finished) {
        BootWatch watch;
        watch.serial = ++m_BootWatchSerial;
        watch.elapsed.start();
        m_WaitingBoot.insert(machineId, watch);
    }
    refreshBoots();
    return true;
}

void LauncherApi::stopObservingMachineStartup(const QString& machineId)
{
    auto watch = m_WaitingBoot.find(machineId);
    if (watch == m_WaitingBoot.end()) return;
    // Keep the terminal watch so management cannot silently restart the same boot.
    watch->finished = true;
    const auto reply = watch->reply;
    watch->reply.clear();
    if (reply) reply->abort();
}

void LauncherApi::refreshBoots()
{
    if (!m_LoggedIn) return;
    for (const QString& machineId : m_WaitingBoot.keys()) {
        auto watch = m_WaitingBoot.find(machineId);
        if (watch == m_WaitingBoot.end() || watch->finished) continue;
        if (watch->elapsed.elapsed() >= 30 * 60000) {
            stopObservingMachineStartup(machineId);
            emit backgroundNotice(tr("Startup monitoring timed out. Check Machines and storage; your request continues on the server."));
            continue;
        }
        if (watch->reply) continue;
        const quint64 serial = watch->serial;
        const quint64 account = m_AuthGeneration;
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("machineId"), machineId);
        watch->reply = request("GET", QStringLiteral("status?") + query.toString(QUrl::FullyEncoded), {}, true,
                [this, machineId, serial, account](int status, const QJsonObject& root) {
            auto current = m_WaitingBoot.find(machineId);
            if (current == m_WaitingBoot.end() || current->serial != serial || current->finished
                    || !m_LoggedIn || account != m_AuthGeneration) return;
            current->reply.clear();
            const auto finishReadFailure = [this, &current, &machineId, &root](bool retryable) {
                if (retryable && ++current->failedReads < 3) {
                    if (!current->errorReported) {
                        current->errorReported = true;
                        emit backgroundNotice(tr("Could not refresh a machine being followed. Retrying shortly; check Machines and storage."));
                    }
                } else {
                    stopObservingMachineStartup(machineId);
                    emit backgroundNotice(responseErrorMessage(root, tr("Startup could not continue. Check Machines and storage.")));
                }
            };
            if (status < 200 || status >= 300) {
                finishReadFailure(status == 401 || retryableStatusFailure(status, root));
                if (status == 401 && m_LoggedIn && account == m_AuthGeneration) refreshTokens();
                return;
            }
            const QString state = root.value(QStringLiteral("state")).toString();
            const QJsonObject session = root.value(QStringLiteral("session")).toObject();
            const QJsonObject machine = session.value(QStringLiteral("machine")).toObject();
            const QJsonObject queue = root.value(QStringLiteral("queue")).toObject();
            if (state.isEmpty() || (!session.isEmpty() && machine.value(QStringLiteral("id")).toString() != machineId) ||
                    (!queue.isEmpty() && queue.value(QStringLiteral("machineId")).toString() != machineId)) {
                qWarning("Startup monitor rejected an invalid or mismatched status");
                finishReadFailure(true);
                return;
            }
            const QString sessionId = session.value(QStringLiteral("id")).toString();
            if (!sessionId.isEmpty()) current->sessionId = sessionId;
            if (state != QStringLiteral("ready")) {
                current->failedReads = 0;
                current->errorReported = false;
                return;
            }
            if (sessionId.isEmpty() || machine.value(QStringLiteral("id")).toString() != machineId) {
                qWarning("Startup monitor rejected ready without its machine and session");
                finishReadFailure(true);
                return;
            }
            m_WaitingBoot.erase(current);
            if (m_ReadySessionByMachine.value(machineId) == sessionId) return;
            m_ReadySessionByMachine.insert(machineId, sessionId);
            if (!sessionNotifyEnabled(QStringLiteral("notifyOnReady"))) return;
            const QString name = machine.value(QStringLiteral("name")).toString(machineId);
            const QString message = tr("%1 is powered on. Open the app to connect.").arg(name);
            emit backgroundNotice(message);
            if (!m_LoggedIn || account != m_AuthGeneration) return;
            emit machineBootReady(machineId, message);
            if (sessionNotifyEnabled(QStringLiteral("soundOnReady"))) playNotifySound();
        }, false, 20000);
    }
}

void LauncherApi::refreshManagement()
{
    if (!m_LoggedIn) return;
    refreshBoots();
    if (m_ManagementLoading) return;
    m_ManagementLoading = true;
    request("GET", QStringLiteral("vm-management"), QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
        m_ManagementLoading = false;
        if (status < 200 || status >= 300 || !root.value(QStringLiteral("machines")).isArray()) {
            m_ManagementError = responseErrorMessage(root, tr("Could not refresh machines and storage. Retrying shortly."));
            if (status == 401) refreshTokens();
            emit managementChanged();
            return;
        }
        m_ManagementError.clear();
        m_Management = root.toVariantMap();
        QSet<QString> currentNotices;
        const auto notifyOnce = [this, &currentNotices](const QString& key, const QString& message, bool own, const QString& setting) {
            currentNotices.insert(key);
            if (m_SeenNotices.contains(key)) return;
            m_SeenNotices.insert(key);
            if ((m_NoticesInitialized || own) && (setting.isEmpty() || sessionNotifyEnabled(setting))) {
                emit backgroundNotice(message);
                if ((setting == QStringLiteral("notifyOnReady") && sessionNotifyEnabled(QStringLiteral("soundOnReady")))
                        || (setting == QStringLiteral("notifyBeforeEnd") && sessionNotifyEnabled(QStringLiteral("soundBeforeEnd"))))
                    playNotifySound();
            }
        };
        for (const QJsonValue& value : root.value(QStringLiteral("operations")).toArray()) {
            const QJsonObject operation = value.toObject();
            const QString state = operation.value(QStringLiteral("state")).toString();
            const QString id = operation.value(QStringLiteral("id")).toString();
            if (state == QStringLiteral("succeeded") || state == QStringLiteral("failed")) {
                notifyOnce(QStringLiteral("operation:") + id + QLatin1Char(':') + state,
                           operation.value(QStringLiteral("message")).toString(), m_OwnOperations.contains(id), QString());
                m_OwnOperations.remove(id);
            }
        }
        QDateTime now = QDateTime::fromString(root.value(QStringLiteral("serverNow")).toString(), Qt::ISODate);
        if (!now.isValid()) now = QDateTime::currentDateTimeUtc();
        for (const QJsonValue& value : root.value(QStringLiteral("machines")).toArray()) {
            const QJsonObject machine = value.toObject();
            const QJsonObject session = machine.value(QStringLiteral("session")).toObject();
            const QString id = machine.value(QStringLiteral("id")).toString();
            const QString name = machine.value(QStringLiteral("name")).toString();
            const QString sessionId = session.value(QStringLiteral("id")).toString();
            if (sessionId.isEmpty()) continue;
            auto watch = m_WaitingBoot.find(id);
            if (watch != m_WaitingBoot.end() && watch->finished && !watch->sessionId.isEmpty()
                    && watch->sessionId != sessionId)
                m_WaitingBoot.erase(watch);
            if (!m_NoticesInitialized && !m_WaitingBoot.contains(id))
                m_ReadySessionByMachine.insert(id, sessionId);
            else if (m_ReadySessionByMachine.value(id) != sessionId && !m_WaitingBoot.contains(id))
                observeMachineStartup(id, m_AuthGeneration);
            watch = m_WaitingBoot.find(id);
            if (watch != m_WaitingBoot.end() && watch->sessionId.isEmpty())
                watch->sessionId = sessionId;
            const QDateTime end = QDateTime::fromString(session.value(QStringLiteral("endAt")).toString(), Qt::ISODate);
            const qint64 remaining = now.msecsTo(end);
            if (end.isValid() && remaining > 0 && remaining <= 5 * 60000) {
                notifyOnce(QStringLiteral("deadline:") + sessionId,
                           tr("Your session on %1 ends in about five minutes. Save your work.").arg(name),
                           true, QStringLiteral("notifyBeforeEnd"));
            }
        }
        m_SeenNotices.intersect(currentNotices);
        m_NoticesInitialized = true;
        emit managementChanged();
    }, false, 20000);
}

void LauncherApi::machineAction(const QString& machineId, const QString& action, const QVariantMap& options)
{
    if (!m_LoggedIn || m_ManagementBusy) return;
    static const QRegularExpression idPattern(QStringLiteral("^[a-fA-F0-9]{24}$"));
    if (!idPattern.match(machineId).hasMatch()) {
        emit managementActionFinished(false, tr("Select a machine before continuing."));
        return;
    }
    QJsonObject body = QJsonObject::fromVariantMap(options);
    body.insert(QStringLiteral("action"), action);
    if (body.value(QStringLiteral("requestId")).toString().isEmpty())
        body.insert(QStringLiteral("requestId"), newOperationRequestId());
    m_ManagementBusy = true;
    m_ManagementError.clear();
    emit managementChanged();
    request("POST", QStringLiteral("machines/") + machineId + QStringLiteral("/actions"), body, true,
            [this, machineId, action](int status, const QJsonObject& root) {
        m_ManagementBusy = false;
        const bool ok = status >= 200 && status < 300;
        if (ok) {
            const QString operationId = root.value(QStringLiteral("operation")).toObject().value(QStringLiteral("id")).toString();
            if (!operationId.isEmpty()) m_OwnOperations.insert(operationId);
            if (action == QStringLiteral("power_on")) observeMachineStartup(machineId, m_AuthGeneration);
            emit managementActionFinished(true, tr("Request received. Follow its progress in Machines and storage."));
            refreshManagement();
            refreshStatus();
        } else {
            m_ManagementError = responseErrorMessage(root, tr("The request could not be confirmed. Retry with the same identifier."));
            emit managementActionFinished(false, m_ManagementError);
        }
        emit managementChanged();
    }, false, 30000);
}

void LauncherApi::retryOperation(const QString& operationId)
{
    if (!m_LoggedIn || m_ManagementBusy) return;
    m_ManagementBusy = true;
    emit managementChanged();
    request("POST", QStringLiteral("vm-operations/") + operationId + QStringLiteral("/retry"), QJsonObject(), true,
            [this, operationId](int status, const QJsonObject& root) {
        m_ManagementBusy = false;
        const bool ok = status >= 200 && status < 300;
        if (ok) m_OwnOperations.insert(operationId);
        m_ManagementError = ok ? QString() : responseErrorMessage(root, tr("Could not resume this operation."));
        emit managementActionFinished(ok, ok ? tr("Operation queued for recovery.") : m_ManagementError);
        emit managementChanged();
        refreshManagement();
    }, false, 30000);
}

void LauncherApi::deleteMachine(const QString& machineId)
{
    if (!m_LoggedIn || machineId.isEmpty()) return;
    setBusy(true);
    request("DELETE", QStringLiteral("machines/") + machineId,
            QJsonObject(), true,
            [this](int status, const QJsonObject& root) {
                setBusy(false);
                if (status >= 200 && status < 300) {
                    emit machineDeleteFinished(true, root.value(QStringLiteral("message")).toString(
                        tr("Máquina excluída.")));
                    fetchMachines(); // atualiza a lista (a VM sumiu)
                } else {
                    emit machineDeleteFinished(false, errorObject(root).value(QStringLiteral("message")).toString(
                        tr("Não consegui excluir a máquina.")));
                }
            });
}

#include "RsaSha256Verifier.h"
#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QJniArray>
#else
#include "CryptoInitializer.h"
#include <QtCrypto>
#endif

namespace Mattermost {
bool verifyRsaSha256(const QByteArray& data, const QByteArray& signature,
                     const QByteArray& publicKeyPem)
{
    if (data.isEmpty() || signature.isEmpty() || publicKeyPem.isEmpty())
        return false;

#ifdef Q_OS_ANDROID
    // The bundled qca-android provider does not implement public-key verification.
    return QJniObject::callStaticMethod<jboolean>(
        "io/github/ri0n/matterleast/RsaSha256Verifier", "verify", "([B[BLjava/lang/String;)Z",
        QJniArray<jbyte>(data).arrayObject(), QJniArray<jbyte>(signature).arrayObject(),
        QJniObject::fromString(QString::fromLatin1(publicKeyPem)).object());
#else
    initializeCrypto();
    QCA::ConvertResult result = QCA::ConvertGood;
    QCA::PublicKey key = QCA::PublicKey::fromPEM(QString::fromUtf8(publicKeyPem), &result);
    if (result != QCA::ConvertGood || key.isNull() || !key.isRSA()
        || !key.canVerify() || key.bitSize() < 2048 || key.bitSize() > 8192
        || signature.size() != (key.bitSize() + 7) / 8)
        return false;

    return key.verifyMessage(data, signature, QCA::EMSA3_SHA256);
#endif
}
} // namespace Mattermost

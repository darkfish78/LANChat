#ifndef LANCHAT_CRYPTO_H
#define LANCHAT_CRYPTO_H

#include <QByteArray>
#include <QString>

// LANChat 房间加密：自包含 AES-256 实现，不依赖外部 OpenSSL。
namespace Crypto {

// 由房间口令派生 32 字节密钥（固定盐 + 多轮迭代，密钥只保存在内存中）
QByteArray deriveKey(const QString &password);

// 房间指纹：判断两端是否使用同一口令；空口令返回固定值，保证开放房间互通
QString roomFingerprint(const QString &password);

// AES-256-CBC，PKCS#7 填充；ivOut 为空时自动生成随机 IV 并返回
QByteArray encryptCbc(const QByteArray &plain, const QByteArray &key,
                      QByteArray *ivOut);
// 解密或填充校验失败返回空数组
QByteArray decryptCbc(const QByteArray &cipher, const QByteArray &key,
                      const QByteArray &iv);

// AES-256-CTR 流式异或，用于 TCP 文件传输；offset 为明文偏移，加解密同函数
QByteArray xorCtr(const QByteArray &data, quint64 offset,
                  const QByteArray &key, const QByteArray &nonce);
QByteArray ctrNonce(const QString &token, const QByteArray &key);

// 内置 NIST 测试向量自检
bool selfTest();

} // namespace Crypto

#endif // LANCHAT_CRYPTO_H

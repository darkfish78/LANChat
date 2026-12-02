#include "crypto.h"

#include <QCryptographicHash>
#include <QUuid>

namespace Crypto {
namespace {

// GF(2^8) 乘法，AES 多项式 x^8+x^4+x^3+x+1
quint8 gmul(quint8 a, quint8 b)
{
    quint8 p = 0;
    for (int i = 0; i < 8; ++i) {
        if (b & 1) {
            p ^= a;
        }
        const bool high = (a & 0x80) != 0;
        a = quint8(a << 1);
        if (high) {
            a ^= 0x1b;
        }
        b = quint8(b >> 1);
    }
    return p;
}

quint8 rotl8(quint8 x, int n)
{
    return quint8((x << n) | (x >> (8 - n)));
}

// 运行时生成 S 盒与逆 S 盒，避免手写 256 项表格出错
struct SBoxes {
    quint8 s[256];
    quint8 inv[256];

    SBoxes()
    {
        for (int i = 0; i < 256; ++i) {
            quint8 x = 0;
            if (i != 0) {
                for (int c = 1; c < 256; ++c) {
                    if (gmul(quint8(i), quint8(c)) == 1) {
                        x = quint8(c);
                        break;
                    }
                }
            }
            const quint8 y = x ^ rotl8(x, 1) ^ rotl8(x, 2)
                             ^ rotl8(x, 3) ^ rotl8(x, 4) ^ 0x63;
            s[i] = y;
            inv[y] = quint8(i);
        }
    }
};

const SBoxes &boxes()
{
    static const SBoxes table;
    return table;
}

// AES-256 密钥扩展：Nk=8， Nr=14，共 60 个 4 字节字
void expandKey(const QByteArray &key, quint8 w[60][4])
{
    const quint8 *s = boxes().s;
    for (int i = 0; i < 8; ++i) {
        for (int j = 0; j < 4; ++j) {
            w[i][j] = quint8(key.at(4 * i + j));
        }
    }
    quint8 rcon = 1;
    for (int i = 8; i < 60; ++i) {
        quint8 t[4] = {w[i - 1][0], w[i - 1][1], w[i - 1][2], w[i - 1][3]};
        if (i % 8 == 0) {
            const quint8 tmp = t[0];
            t[0] = quint8(s[t[1]] ^ rcon);
            t[1] = s[t[2]];
            t[2] = s[t[3]];
            t[3] = s[tmp];
            rcon = gmul(rcon, 2);
        } else if (i % 8 == 4) {
            for (int j = 0; j < 4; ++j) {
                t[j] = s[t[j]];
            }
        }
        for (int j = 0; j < 4; ++j) {
            w[i][j] = quint8(w[i - 8][j] ^ t[j]);
        }
    }
}

void addRoundKey(quint8 st[16], const quint8 w[60][4], int round)
{
    for (int c = 0; c < 4; ++c) {
        for (int j = 0; j < 4; ++j) {
            st[4 * c + j] ^= w[4 * round + c][j];
        }
    }
}

void shiftRows(quint8 st[16])
{
    quint8 t[16];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            t[r + 4 * c] = st[r + 4 * ((c + r) % 4)];
        }
    }
    for (int i = 0; i < 16; ++i) {
        st[i] = t[i];
    }
}

void invShiftRows(quint8 st[16])
{
    quint8 t[16];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            t[r + 4 * ((c + r) % 4)] = st[r + 4 * c];
        }
    }
    for (int i = 0; i < 16; ++i) {
        st[i] = t[i];
    }
}

void mixColumns(quint8 st[16])
{
    for (int c = 0; c < 4; ++c) {
        const quint8 a0 = st[4 * c], a1 = st[4 * c + 1];
        const quint8 a2 = st[4 * c + 2], a3 = st[4 * c + 3];
        st[4 * c]     = gmul(a0, 2) ^ gmul(a1, 3) ^ a2 ^ a3;
        st[4 * c + 1] = a0 ^ gmul(a1, 2) ^ gmul(a2, 3) ^ a3;
        st[4 * c + 2] = a0 ^ a1 ^ gmul(a2, 2) ^ gmul(a3, 3);
        st[4 * c + 3] = gmul(a0, 3) ^ a1 ^ a2 ^ gmul(a3, 2);
    }
}

void invMixColumns(quint8 st[16])
{
    for (int c = 0; c < 4; ++c) {
        const quint8 a0 = st[4 * c], a1 = st[4 * c + 1];
        const quint8 a2 = st[4 * c + 2], a3 = st[4 * c + 3];
        st[4 * c]     = gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9);
        st[4 * c + 1] = gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13);
        st[4 * c + 2] = gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11);
        st[4 * c + 3] = gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14);
    }
}

void encryptBlock(const quint8 in[16], quint8 out[16], const quint8 w[60][4])
{
    const quint8 *s = boxes().s;
    for (int i = 0; i < 16; ++i) {
        out[i] = in[i];
    }
    addRoundKey(out, w, 0);
    for (int r = 1; r < 14; ++r) {
        for (int i = 0; i < 16; ++i) {
            out[i] = s[out[i]];
        }
        shiftRows(out);
        mixColumns(out);
        addRoundKey(out, w, r);
    }
    for (int i = 0; i < 16; ++i) {
        out[i] = s[out[i]];
    }
    shiftRows(out);
    addRoundKey(out, w, 14);
}

void decryptBlock(const quint8 in[16], quint8 out[16], const quint8 w[60][4])
{
    const quint8 *inv = boxes().inv;
    for (int i = 0; i < 16; ++i) {
        out[i] = in[i];
    }
    addRoundKey(out, w, 14);
    for (int r = 13; r >= 1; --r) {
        invShiftRows(out);
        for (int i = 0; i < 16; ++i) {
            out[i] = inv[out[i]];
        }
        addRoundKey(out, w, r);
        invMixColumns(out);
    }
    invShiftRows(out);
    for (int i = 0; i < 16; ++i) {
        out[i] = inv[out[i]];
    }
    addRoundKey(out, w, 0);
}

QByteArray paddedKey(const QByteArray &key)
{
    QByteArray k = key.left(32);
    while (k.size() < 32) {
        k.append(char(0));
    }
    return k;
}

} // namespace

QByteArray deriveKey(const QString &password)
{
    const QByteArray seed = QByteArray("LANChat-P2-AES256-v1:") + password.toUtf8();
    QByteArray hash = QCryptographicHash::hash(seed, QCryptographicHash::Sha256);
    // 多轮迭代增加离线爆破成本；密钥只在程序内存中保存，不写磁盘
    for (int i = 0; i < 2048; ++i) {
        hash = QCryptographicHash::hash(hash + seed, QCryptographicHash::Sha256);
    }
    return hash.left(32);
}

QString roomFingerprint(const QString &password)
{
    const QByteArray seed = QByteArray("LANChat-P2-room-v1:")
                            + (password.isEmpty() ? QByteArray("<open>") : password.toUtf8());
    return QString::fromLatin1(
        QCryptographicHash::hash(seed, QCryptographicHash::Sha256).toHex().left(10));
}

QByteArray encryptCbc(const QByteArray &plain, const QByteArray &key, QByteArray *ivOut)
{
    quint8 w[60][4];
    expandKey(paddedKey(key), w);

    // QUuid v4 提供足够随机的 16 字节 IV
    QByteArray iv = QUuid::createUuid().toRfc4122();
    while (iv.size() < 16) {
        iv.append(char(0));
    }
    iv = iv.left(16);
    if (ivOut) {
        *ivOut = iv;
    }

    int pad = 16 - (plain.size() % 16);
    if (pad == 0) {
        pad = 16;
    }
    QByteArray data = plain;
    data.append(QByteArray(pad, char(pad)));

    QByteArray out;
    out.reserve(data.size());
    quint8 prev[16], block[16], cipher[16];
    for (int i = 0; i < 16; ++i) {
        prev[i] = quint8(iv.at(i));
    }
    for (int off = 0; off < data.size(); off += 16) {
        for (int i = 0; i < 16; ++i) {
            block[i] = quint8(data.at(off + i)) ^ prev[i];
        }
        encryptBlock(block, cipher, w);
        for (int i = 0; i < 16; ++i) {
            out.append(char(cipher[i]));
            prev[i] = cipher[i];
        }
    }
    return out;
}

QByteArray decryptCbc(const QByteArray &cipher, const QByteArray &key, const QByteArray &iv)
{
    if (cipher.isEmpty() || (cipher.size() % 16) != 0 || iv.size() != 16) {
        return QByteArray();
    }
    quint8 w[60][4];
    expandKey(paddedKey(key), w);

    quint8 prev[16], plain[16], block[16];
    for (int i = 0; i < 16; ++i) {
        prev[i] = quint8(iv.at(i));
    }
    QByteArray out;
    out.reserve(cipher.size());
    for (int off = 0; off < cipher.size(); off += 16) {
        for (int i = 0; i < 16; ++i) {
            block[i] = quint8(cipher.at(off + i));
        }
        decryptBlock(block, plain, w);
        for (int i = 0; i < 16; ++i) {
            out.append(char(plain[i] ^ prev[i]));
            prev[i] = block[i];
        }
    }
    const int pad = quint8(out.at(out.size() - 1));
    if (pad < 1 || pad > 16 || pad > out.size()) {
        return QByteArray();
    }
    for (int i = 0; i < pad; ++i) {
        if (quint8(out.at(out.size() - 1 - i)) != pad) {
            return QByteArray();
        }
    }
    out.chop(pad);
    return out;
}

QByteArray ctrNonce(const QString &token, const QByteArray &key)
{
    const QByteArray seed = token.toUtf8() + key + QByteArray("LANChat-CTR-v1");
    return QCryptographicHash::hash(seed, QCryptographicHash::Sha256).left(16);
}

QByteArray xorCtr(const QByteArray &data, quint64 offset,
                  const QByteArray &key, const QByteArray &nonce)
{
    if (data.isEmpty() || nonce.size() < 16) {
        return QByteArray();
    }
    quint8 w[60][4];
    expandKey(paddedKey(key), w);

    QByteArray out = data;
    quint64 blockIndex = offset / 16;
    int skip = int(offset % 16);
    for (int pos = 0; pos < out.size();) {
        quint8 counter[16];
        for (int i = 0; i < 12; ++i) {
            counter[i] = quint8(nonce.at(i));
        }
        for (int i = 0; i < 4; ++i) {
            counter[12 + i] = quint8((blockIndex >> (8 * (3 - i))) & 0xff);
        }
        quint8 stream[16];
        encryptBlock(counter, stream, w);
        while (skip < 16 && pos < out.size()) {
            out[pos] = char(quint8(out.at(pos)) ^ stream[skip]);
            ++pos;
            ++skip;
        }
        skip = 0;
        ++blockIndex;
    }
    return out;
}

bool selfTest()
{
    // FIPS-197 AES-256 已知答案
    const QByteArray key = QByteArray::fromHex("000102030405060708090a0b0c0d0e0f"
                                               "101112131415161718191a1b1c1d1e1f");
    const QByteArray plain = QByteArray::fromHex("00112233445566778899aabbccddeeff");
    const QByteArray expected = QByteArray::fromHex("8ea2b7ca516745bfeafc49904b496089");

    quint8 w[60][4];
    expandKey(key, w);
    quint8 block[16];
    encryptBlock(reinterpret_cast<const quint8 *>(plain.constData()), block, w);
    if (QByteArray(reinterpret_cast<const char *>(block), 16) != expected) {
        return false;
    }

    QByteArray generatedIv;
    const QByteArray wrapped = encryptCbc(plain, key, &generatedIv);
    if (decryptCbc(wrapped, key, generatedIv) != plain) {
        return false;
    }
    if (xorCtr(xorCtr(plain, 3, key, QByteArray(16, char(7))), 3,
               key, QByteArray(16, char(7))) != plain) {
        return false;
    }
    return true;
}

} // namespace Crypto

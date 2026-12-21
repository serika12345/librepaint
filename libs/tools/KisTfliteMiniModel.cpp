/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisTfliteMiniModel.h"

#include <QFile>
#include <QHash>
#include <QtGlobal>

#include <QCryptographicHash>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace
{
constexpr quint64 MaximumModelElements = 1u << 20;
constexpr quint64 MaximumTotalElements = 1u << 22;
constexpr quint64 MaximumVectorCount = 1u << 20;

bool reject(QString *error, const QString &reason)
{
    if (error) *error = reason;
    return false;
}

class FlatBuffer
{
public:
    explicit FlatBuffer(const QByteArray &data)
        : m_data(reinterpret_cast<const quint8 *>(data.constData()))
        , m_size(quint64(data.size()))
    {
    }

    const quint8 *raw(quint64 pos) const { return m_data + pos; }

    bool has(quint64 pos, quint64 length) const
    {
        return pos <= m_size && length <= m_size - pos;
    }

    bool u8(quint64 pos, quint8 &value) const
    {
        if (!has(pos, 1)) return false;
        value = m_data[pos];
        return true;
    }

    bool u32(quint64 pos, quint32 &value) const
    {
        if (!has(pos, 4)) return false;
        value = quint32(m_data[pos])
            | (quint32(m_data[pos + 1]) << 8)
            | (quint32(m_data[pos + 2]) << 16)
            | (quint32(m_data[pos + 3]) << 24);
        return true;
    }

    bool i32(quint64 pos, qint32 &value) const
    {
        quint32 rawValue = 0;
        if (!u32(pos, rawValue)) return false;
        std::memcpy(&value, &rawValue, sizeof(value));
        return true;
    }

    bool f32(quint64 pos, float &value) const
    {
        quint32 rawValue = 0;
        if (!u32(pos, rawValue)) return false;
        std::memcpy(&value, &rawValue, sizeof(value));
        return true;
    }

    bool root(quint64 &tablePos) const
    {
        quint32 offset = 0;
        if (!u32(0, offset)) return false;
        if (!has(0, quint64(offset))) return false;
        tablePos = quint64(offset);
        return tablePos < m_size;
    }

    /// Follows the unsigned offset stored at pos to the object it points to.
    bool indirect(quint64 pos, quint64 &target) const
    {
        quint32 offset = 0;
        if (!u32(pos, offset)) return false;
        if (!has(pos, quint64(offset))) return false;
        target = pos + quint64(offset);
        return target < m_size;
    }

    /// Finds a field of a table. Returns false when the field is absent.
    bool field(quint64 tablePos, int index, quint64 &fieldPos) const
    {
        qint32 vtableOffset = 0;
        if (!i32(tablePos, vtableOffset)) return false;

        const qint64 signedVtable = qint64(tablePos) - qint64(vtableOffset);
        if (signedVtable < 0 || quint64(signedVtable) >= m_size) return false;
        const quint64 vtable = quint64(signedVtable);
        if (!has(vtable, 4)) return false;

        const quint16 vtableSize = quint16(m_data[vtable])
            | (quint16(m_data[vtable + 1]) << 8);
        if (vtableSize < 4 || !has(vtable, vtableSize)) return false;

        const int slot = 4 + 2 * index;
        if (slot + 2 > vtableSize) return false;
        const quint16 offset = quint16(m_data[vtable + quint64(slot)])
            | (quint16(m_data[vtable + quint64(slot) + 1]) << 8);
        if (offset == 0) return false;
        if (!has(tablePos, offset)) return false;

        fieldPos = tablePos + quint64(offset);
        return true;
    }

    bool vector(quint64 fieldPos, quint32 &count, quint64 &start, quint64 elementSize) const
    {
        quint64 vecPos = 0;
        if (!indirect(fieldPos, vecPos)) return false;

        quint32 length = 0;
        if (!u32(vecPos, length)) return false;
        if (length > MaximumVectorCount) return false;

        const quint64 startPos = vecPos + 4;
        if (startPos > m_size) return false;
        if (!has(startPos, quint64(length) * elementSize)) return false;

        count = length;
        start = startPos;
        return true;
    }

    bool string(quint64 fieldPos, QString &value) const
    {
        quint32 count = 0;
        quint64 start = 0;
        if (!vector(fieldPos, count, start, 1)) return false;
        value = QString::fromUtf8(reinterpret_cast<const char *>(raw(start)), int(count));
        return true;
    }

    bool tableAt(quint64 elementPos, quint64 &tablePos) const
    {
        quint64 target = 0;
        if (!indirect(elementPos, target)) return false;
        tablePos = target;
        return true;
    }

private:
    const quint8 *m_data = nullptr;
    quint64 m_size = 0;
};

bool readIntVector(const FlatBuffer &buffer, quint64 fieldPos, std::vector<qint32> &values)
{
    quint32 count = 0;
    quint64 start = 0;
    if (!buffer.vector(fieldPos, count, start, 4)) return false;

    values.resize(size_t(count));
    for (quint32 k = 0; k < count; ++k) {
        qint32 value = 0;
        if (!buffer.i32(start + 4 * quint64(k), value)) return false;
        values[size_t(k)] = value;
    }
    return true;
}

bool readOptionalIntVector(const FlatBuffer &buffer, quint64 table, int index,
                           std::vector<qint32> &values)
{
    quint64 fieldPos = 0;
    if (!buffer.field(table, index, fieldPos)) {
        values.clear();
        return true;
    }
    return readIntVector(buffer, fieldPos, values);
}

struct BufferInfo {
    bool hasData = false;
    quint64 start = 0;
    quint32 length = 0;
};

struct TensorInfo {
    std::vector<qint32> dims;
    int count = 0;
    bool constant = false;
    quint64 dataStart = 0;
};

struct Operation {
    enum Kind {
        Concatenation,
        FullyConnected,
        Gelu
    };

    Kind kind = Gelu;
    std::vector<int> inputs;
    int output = -1;
};
} // namespace

struct KisTfliteMiniModel::Private
{
    bool parse(const QByteArray &data, QString *error);

    bool loaded = false;
    QString sha256;
    int inputLength = 0;
    int outputLength = 0;
    int operationCount = 0;
    int inputIndex[5] = {-1, -1, -1, -1, -1};
    int outputIndex[4] = {-1, -1, -1, -1};
    std::vector<int> tensorOffsets;
    std::vector<int> tensorCounts;
    std::vector<float> values;
    std::vector<Operation> operations;
};

bool KisTfliteMiniModel::Private::parse(const QByteArray &data, QString *error)
{
    Private &model = *this;
    if (data.size() < 8) return reject(error, QStringLiteral("file is too short"));
    if (data.mid(4, 4) != QByteArray("TFL3")) {
        return reject(error, QStringLiteral("file identifier is not TFL3"));
    }

    FlatBuffer buffer(data);
    quint64 root = 0;
    if (!buffer.root(root)) return reject(error, QStringLiteral("invalid flatbuffer root"));

    // Operator codes.
    quint64 fieldPos = 0;
    if (!buffer.field(root, 1, fieldPos)) {
        return reject(error, QStringLiteral("operator codes are missing"));
    }
    quint32 codeCount = 0;
    quint64 codeStart = 0;
    if (!buffer.vector(fieldPos, codeCount, codeStart, 4) || codeCount == 0) {
        return reject(error, QStringLiteral("invalid operator codes"));
    }

    std::vector<qint32> codes;
    codes.reserve(size_t(codeCount));
    for (quint32 k = 0; k < codeCount; ++k) {
        quint64 table = 0;
        if (!buffer.tableAt(codeStart + 4 * quint64(k), table)) {
            return reject(error, QStringLiteral("invalid operator code table"));
        }
        qint32 code = 0;
        quint64 codeField = 0;
        if (buffer.field(table, 3, codeField)) {
            if (!buffer.i32(codeField, code)) {
                return reject(error, QStringLiteral("invalid operator code"));
            }
        } else if (buffer.field(table, 0, codeField)) {
            quint8 deprecated = 0;
            if (!buffer.u8(codeField, deprecated)) {
                return reject(error, QStringLiteral("invalid operator code"));
            }
            code = qint8(deprecated);
        }
        if (code != 2 && code != 9 && code != 150) {
            return reject(error, QStringLiteral("unsupported operator code %1").arg(code));
        }
        codes.push_back(code);
    }

    // One subgraph.
    if (!buffer.field(root, 2, fieldPos)) {
        return reject(error, QStringLiteral("subgraphs are missing"));
    }
    quint32 subgraphCount = 0;
    quint64 subgraphStart = 0;
    if (!buffer.vector(fieldPos, subgraphCount, subgraphStart, 4) || subgraphCount != 1) {
        return reject(error, QStringLiteral("expected one subgraph"));
    }
    quint64 subgraph = 0;
    if (!buffer.tableAt(subgraphStart, subgraph)) {
        return reject(error, QStringLiteral("invalid subgraph"));
    }

    // Buffers.
    if (!buffer.field(root, 4, fieldPos)) {
        return reject(error, QStringLiteral("buffers are missing"));
    }
    quint32 bufferCount = 0;
    quint64 bufferStart = 0;
    if (!buffer.vector(fieldPos, bufferCount, bufferStart, 4) || bufferCount == 0) {
        return reject(error, QStringLiteral("invalid buffers"));
    }

    std::vector<BufferInfo> buffers(static_cast<size_t>(bufferCount));
    for (quint32 k = 0; k < bufferCount; ++k) {
        quint64 table = 0;
        if (!buffer.tableAt(bufferStart + 4 * quint64(k), table)) {
            return reject(error, QStringLiteral("invalid buffer table"));
        }
        quint64 dataField = 0;
        if (buffer.field(table, 0, dataField)) {
            quint32 length = 0;
            quint64 start = 0;
            if (!buffer.vector(dataField, length, start, 1)) {
                return reject(error, QStringLiteral("buffer is out of range"));
            }
            if (length != 0) {
                buffers[size_t(k)].hasData = true;
                buffers[size_t(k)].start = start;
                buffers[size_t(k)].length = length;
            }
        }
    }

    // Tensors.
    if (!buffer.field(subgraph, 0, fieldPos)) {
        return reject(error, QStringLiteral("tensors are missing"));
    }
    quint32 tensorCount = 0;
    quint64 tensorStart = 0;
    if (!buffer.vector(fieldPos, tensorCount, tensorStart, 4) || tensorCount == 0) {
        return reject(error, QStringLiteral("invalid tensors"));
    }

    std::vector<TensorInfo> tensors(static_cast<size_t>(tensorCount));
    quint64 totalElements = 0;
    for (quint32 k = 0; k < tensorCount; ++k) {
        quint64 table = 0;
        if (!buffer.tableAt(tensorStart + 4 * quint64(k), table)) {
            return reject(error, QStringLiteral("invalid tensor table"));
        }
        TensorInfo &tensor = tensors[size_t(k)];

        quint64 shapeField = 0;
        if (buffer.field(table, 0, shapeField)) {
            if (!readIntVector(buffer, shapeField, tensor.dims)) {
                return reject(error, QStringLiteral("invalid tensor shape"));
            }
            quint64 count = 1;
            for (qint32 dim : tensor.dims) {
                if (dim <= 0) return reject(error, QStringLiteral("invalid tensor shape"));
                if (quint64(dim) > MaximumModelElements / count) {
                    return reject(error, QStringLiteral("tensor is too large"));
                }
                count *= quint64(dim);
            }
            tensor.count = int(count);
        } else {
            tensor.count = 1;
        }
        if (tensor.count <= 0) return reject(error, QStringLiteral("invalid tensor size"));

        quint8 type = 0;
        quint64 typeField = 0;
        if (buffer.field(table, 1, typeField)) {
            if (!buffer.u8(typeField, type)) {
                return reject(error, QStringLiteral("invalid tensor type"));
            }
        }
        if (type != 0) return reject(error, QStringLiteral("tensor is not float32"));

        quint32 bufferIndex = 0;
        quint64 bufferField = 0;
        if (buffer.field(table, 2, bufferField)) {
            if (!buffer.u32(bufferField, bufferIndex)) {
                return reject(error, QStringLiteral("invalid tensor buffer"));
            }
        }
        if (bufferIndex >= bufferCount) {
            return reject(error, QStringLiteral("tensor buffer is out of range"));
        }

        quint64 quantField = 0;
        if (buffer.field(table, 4, quantField)) {
            quint64 quantTable = 0;
            if (!buffer.indirect(quantField, quantTable)) {
                return reject(error, QStringLiteral("invalid quantization table"));
            }
            for (int qf = 0; qf < 4; ++qf) {
                quint64 qField = 0;
                if (!buffer.field(quantTable, qf, qField)) continue;
                quint32 qCount = 0;
                quint64 qStart = 0;
                if (!buffer.vector(qField, qCount, qStart, 1)) {
                    return reject(error, QStringLiteral("invalid quantization vector"));
                }
                if (qCount != 0) {
                    return reject(error, QStringLiteral("quantized tensor is not supported"));
                }
            }
        }

        const BufferInfo &bufferInfo = buffers[bufferIndex];
        if (bufferInfo.hasData) {
            if (quint64(bufferInfo.length) != quint64(tensor.count) * 4) {
                return reject(error, QStringLiteral("buffer size does not match tensor"));
            }
            tensor.constant = true;
            tensor.dataStart = bufferInfo.start;
        }

        totalElements += quint64(tensor.count);
        if (totalElements > MaximumTotalElements) {
            return reject(error, QStringLiteral("model tensors are too large"));
        }
    }

    // Subgraph inputs and outputs.
    std::vector<qint32> subgraphInputs;
    std::vector<qint32> subgraphOutputs;
    if (!readOptionalIntVector(buffer, subgraph, 1, subgraphInputs)
        || !readOptionalIntVector(buffer, subgraph, 2, subgraphOutputs)) {
        return reject(error, QStringLiteral("invalid subgraph inputs or outputs"));
    }
    const auto validateIndexList = [tensorCount](std::vector<qint32> &list) {
        std::sort(list.begin(), list.end());
        if (std::adjacent_find(list.begin(), list.end()) != list.end()) return false;
        for (qint32 value : list) {
            if (value < 0 || value >= qint32(tensorCount)) return false;
        }
        return true;
    };
    if (!validateIndexList(subgraphInputs) || !validateIndexList(subgraphOutputs)) {
        return reject(error, QStringLiteral("subgraph tensor index is out of range"));
    }

    // Signature.
    quint64 signatureField = 0;
    if (!buffer.field(root, 7, signatureField)) {
        return reject(error, QStringLiteral("signature is missing"));
    }
    quint32 signatureCount = 0;
    quint64 signatureStart = 0;
    if (!buffer.vector(signatureField, signatureCount, signatureStart, 4)) {
        return reject(error, QStringLiteral("invalid signatures"));
    }
    quint64 serving = 0;
    int servingCount = 0;
    for (quint32 k = 0; k < signatureCount; ++k) {
        quint64 table = 0;
        if (!buffer.tableAt(signatureStart + 4 * quint64(k), table)) {
            return reject(error, QStringLiteral("invalid signature table"));
        }
        quint64 keyField = 0;
        QString key;
        if (!buffer.field(table, 2, keyField) || !buffer.string(keyField, key)) {
            return reject(error, QStringLiteral("signature key is missing"));
        }
        if (key == QStringLiteral("serving_default")) {
            serving = table;
            ++servingCount;
        }
    }
    if (servingCount != 1) {
        return reject(error, QStringLiteral("signature serving_default is missing or duplicated"));
    }

    const auto readTensorMaps = [&](int fieldIndex, QHash<QString, int> &map) -> bool {
        quint64 mapsField = 0;
        if (!buffer.field(serving, fieldIndex, mapsField)) {
            return reject(error, QStringLiteral("signature map is missing"));
        }
        quint32 count = 0;
        quint64 start = 0;
        if (!buffer.vector(mapsField, count, start, 4)) {
            return reject(error, QStringLiteral("invalid signature map"));
        }
        for (quint32 k = 0; k < count; ++k) {
            quint64 table = 0;
            if (!buffer.tableAt(start + 4 * quint64(k), table)) {
                return reject(error, QStringLiteral("invalid tensor map"));
            }
            quint64 nameField = 0;
            QString name;
            if (!buffer.field(table, 0, nameField) || !buffer.string(nameField, name)) {
                return reject(error, QStringLiteral("tensor map name is missing"));
            }
            quint32 index = 0;
            quint64 indexField = 0;
            if (buffer.field(table, 1, indexField)) {
                if (!buffer.u32(indexField, index)) {
                    return reject(error, QStringLiteral("invalid tensor map index"));
                }
            }
            if (index >= tensorCount) {
                return reject(error, QStringLiteral("tensor map index is out of range"));
            }
            if (map.contains(name)) {
                return reject(error, QStringLiteral("duplicate tensor map name"));
            }
            map.insert(name, int(index));
        }
        return true;
    };

    QHash<QString, int> signatureInputs;
    QHash<QString, int> signatureOutputs;
    if (!readTensorMaps(0, signatureInputs)) return false;
    if (!readTensorMaps(1, signatureOutputs)) return false;

    const char *const inputNames[5] = {"r", "phi", "pressure", "tilt", "orientation"};
    const char *const outputNames[4] = {"r", "phi", "pressure", "z"};
    if (signatureInputs.size() != 5) {
        return reject(error, QStringLiteral("signature input names do not match"));
    }
    for (const char *name : inputNames) {
        if (!signatureInputs.contains(QString::fromLatin1(name))) {
            return reject(error, QStringLiteral("signature input names do not match"));
        }
    }
    if (signatureOutputs.size() != 4) {
        return reject(error, QStringLiteral("signature output names do not match"));
    }
    for (const char *name : outputNames) {
        if (!signatureOutputs.contains(QString::fromLatin1(name))) {
            return reject(error, QStringLiteral("signature output names do not match"));
        }
    }

    std::vector<qint32> signatureInputIndices;
    for (auto it = signatureInputs.cbegin(); it != signatureInputs.cend(); ++it) {
        signatureInputIndices.push_back(qint32(it.value()));
    }
    std::sort(signatureInputIndices.begin(), signatureInputIndices.end());
    if (signatureInputIndices != subgraphInputs) {
        return reject(error, QStringLiteral("signature inputs and subgraph inputs differ"));
    }

    std::vector<qint32> signatureOutputIndices;
    for (auto it = signatureOutputs.cbegin(); it != signatureOutputs.cend(); ++it) {
        signatureOutputIndices.push_back(qint32(it.value()));
    }
    std::sort(signatureOutputIndices.begin(), signatureOutputIndices.end());
    if (signatureOutputIndices != subgraphOutputs) {
        return reject(error, QStringLiteral("signature outputs and subgraph outputs differ"));
    }

    const auto checkShape = [&tensors](int index, const char *what, QString *error) {
        const TensorInfo &tensor = tensors[size_t(index)];
        if (tensor.dims.size() != 2 || tensor.dims[0] != 1
            || tensor.dims[1] != KisTfliteMiniModel::Length) {
            return reject(error, QStringLiteral("unexpected %1 shape").arg(QString::fromLatin1(what)));
        }
        return true;
    };
    for (const char *name : inputNames) {
        if (!checkShape(signatureInputs.value(QString::fromLatin1(name)), "input", error)) {
            return false;
        }
    }
    for (const char *name : outputNames) {
        if (!checkShape(signatureOutputs.value(QString::fromLatin1(name)), "output", error)) {
            return false;
        }
    }

    // Operators.
    quint64 operatorsField = 0;
    if (!buffer.field(subgraph, 3, operatorsField)) {
        return reject(error, QStringLiteral("operators are missing"));
    }
    quint32 operatorCount = 0;
    quint64 operatorStart = 0;
    if (!buffer.vector(operatorsField, operatorCount, operatorStart, 4)
        || operatorCount == 0) {
        return reject(error, QStringLiteral("invalid operators"));
    }

    std::vector<Operation> operations;
    operations.reserve(size_t(operatorCount));
    for (quint32 k = 0; k < operatorCount; ++k) {
        quint64 table = 0;
        if (!buffer.tableAt(operatorStart + 4 * quint64(k), table)) {
            return reject(error, QStringLiteral("invalid operator table"));
        }

        quint32 opcodeIndex = 0;
        quint64 field = 0;
        if (buffer.field(table, 0, field)) {
            if (!buffer.u32(field, opcodeIndex)) {
                return reject(error, QStringLiteral("invalid operator opcode index"));
            }
        }
        if (opcodeIndex >= codeCount) {
            return reject(error, QStringLiteral("operator opcode index is out of range"));
        }
        const qint32 code = codes[opcodeIndex];

        std::vector<qint32> inputList;
        std::vector<qint32> outputList;
        if (!readOptionalIntVector(buffer, table, 1, inputList)
            || !readOptionalIntVector(buffer, table, 2, outputList)) {
            return reject(error, QStringLiteral("invalid operator tensors"));
        }
        if (outputList.size() != 1) {
            return reject(error, QStringLiteral("operator output count is not one"));
        }
        const qint32 output = outputList[0];
        if (output < 0 || output >= qint32(tensorCount)) {
            return reject(error, QStringLiteral("operator output is out of range"));
        }

        quint64 optionsTable = 0;
        bool hasOptions = false;
        if (buffer.field(table, 4, field)) {
            if (!buffer.indirect(field, optionsTable)) {
                return reject(error, QStringLiteral("invalid operator options"));
            }
            hasOptions = true;
        }

        const auto validInput = [tensorCount](qint32 index, bool allowMinusOne) {
            if (index == -1) return allowMinusOne;
            return index >= 0 && index < qint32(tensorCount);
        };

        if (code == 2) {
            if (inputList.empty()) {
                return reject(error, QStringLiteral("concatenation has no inputs"));
            }
            qint32 axis = 0;
            if (hasOptions && buffer.field(optionsTable, 0, field)) {
                if (!buffer.i32(field, axis)) {
                    return reject(error, QStringLiteral("invalid concatenation axis"));
                }
            }
            if (axis != -1) {
                return reject(error, QStringLiteral("concatenation axis is not the last"));
            }

            const TensorInfo &outTensor = tensors[size_t(output)];
            if (outTensor.dims.empty()) {
                return reject(error, QStringLiteral("concatenation output is a scalar"));
            }
            const std::vector<qint32> outLeading(outTensor.dims.begin(), outTensor.dims.end() - 1);
            quint64 sumLast = 0;
            std::vector<int> inputs;
            for (qint32 inputValue : inputList) {
                if (!validInput(inputValue, false)) {
                    return reject(error, QStringLiteral("concatenation input is out of range"));
                }
                const TensorInfo &inTensor = tensors[size_t(inputValue)];
                if (inTensor.dims.size() != outTensor.dims.size() || inTensor.dims.empty()) {
                    return reject(error, QStringLiteral("concatenation rank mismatch"));
                }
                if (!std::equal(inTensor.dims.begin(), inTensor.dims.end() - 1, outLeading.begin())) {
                    return reject(error, QStringLiteral("concatenation shape mismatch"));
                }
                sumLast += quint64(inTensor.dims.back());
                inputs.push_back(int(inputValue));
            }
            if (sumLast != quint64(outTensor.dims.back())) {
                return reject(error, QStringLiteral("concatenation size mismatch"));
            }

            Operation op;
            op.kind = Operation::Concatenation;
            op.inputs = std::move(inputs);
            op.output = int(output);
            operations.push_back(std::move(op));
        } else if (code == 9) {
            if (inputList.size() != 2 && inputList.size() != 3) {
                return reject(error, QStringLiteral("fully connected input count"));
            }
            if (!validInput(inputList[0], false) || !validInput(inputList[1], false)) {
                return reject(error, QStringLiteral("fully connected input is out of range"));
            }
            qint32 biasIndex = -1;
            if (inputList.size() == 3) {
                if (!validInput(inputList[2], true)) {
                    return reject(error, QStringLiteral("fully connected bias is out of range"));
                }
                biasIndex = inputList[2];
            }

            quint8 fusedActivation = 0;
            quint8 weightsFormat = 0;
            quint8 keepNumDims = 0;
            quint8 asymmetricQuantize = 0;
            if (hasOptions) {
                if (buffer.field(optionsTable, 0, field) && !buffer.u8(field, fusedActivation)) {
                    return reject(error, QStringLiteral("invalid fully connected options"));
                }
                if (buffer.field(optionsTable, 1, field) && !buffer.u8(field, weightsFormat)) {
                    return reject(error, QStringLiteral("invalid fully connected options"));
                }
                if (buffer.field(optionsTable, 2, field) && !buffer.u8(field, keepNumDims)) {
                    return reject(error, QStringLiteral("invalid fully connected options"));
                }
                if (buffer.field(optionsTable, 3, field) && !buffer.u8(field, asymmetricQuantize)) {
                    return reject(error, QStringLiteral("invalid fully connected options"));
                }
            }
            if (fusedActivation != 0) {
                return reject(error, QStringLiteral("fully connected fused activation is set"));
            }
            if (weightsFormat != 0) {
                return reject(error, QStringLiteral("fully connected weights format is not default"));
            }
            if (keepNumDims != 0) {
                return reject(error, QStringLiteral("fully connected keep_num_dims is set"));
            }
            if (asymmetricQuantize != 0) {
                return reject(error, QStringLiteral("fully connected quantized inputs are not supported"));
            }

            const int input = int(inputList[0]);
            const int weight = int(inputList[1]);
            const int bias = int(biasIndex);
            const TensorInfo &inTensor = tensors[size_t(input)];
            const TensorInfo &weightTensor = tensors[size_t(weight)];
            const TensorInfo &outTensor = tensors[size_t(output)];
            if (!weightTensor.constant) {
                return reject(error, QStringLiteral("fully connected weight is not constant"));
            }
            if (weightTensor.dims.size() != 2) {
                return reject(error, QStringLiteral("fully connected weight shape"));
            }
            const int outDim = int(weightTensor.dims[0]);
            const int inDim = int(weightTensor.dims[1]);
            if (inTensor.dims.size() != 2 || inTensor.dims[0] != 1
                || inTensor.dims[1] != inDim) {
                return reject(error, QStringLiteral("fully connected input shape"));
            }
            if (outTensor.dims.size() != 2 || outTensor.dims[0] != 1
                || outTensor.dims[1] != outDim) {
                return reject(error, QStringLiteral("fully connected output shape"));
            }
            if (weightTensor.count != outDim * inDim) {
                return reject(error, QStringLiteral("fully connected weight size"));
            }
            if (bias >= 0) {
                const TensorInfo &biasTensor = tensors[size_t(bias)];
                if (!biasTensor.constant) {
                    return reject(error, QStringLiteral("fully connected bias is not constant"));
                }
                if (biasTensor.dims.size() != 1 || biasTensor.dims[0] != outDim) {
                    return reject(error, QStringLiteral("fully connected bias shape"));
                }
            }

            Operation op;
            op.kind = Operation::FullyConnected;
            op.inputs = {input, weight, bias};
            op.output = int(output);
            operations.push_back(std::move(op));
        } else {
            if (inputList.size() != 1) {
                return reject(error, QStringLiteral("GELU input count"));
            }
            if (!validInput(inputList[0], false)) {
                return reject(error, QStringLiteral("GELU input is out of range"));
            }
            quint8 approximate = 0;
            if (hasOptions && buffer.field(optionsTable, 0, field)) {
                if (!buffer.u8(field, approximate)) {
                    return reject(error, QStringLiteral("invalid GELU options"));
                }
            }
            if (approximate != 0) {
                return reject(error, QStringLiteral("GELU approximate is set"));
            }
            const TensorInfo &inTensor = tensors[size_t(inputList[0])];
            const TensorInfo &outTensor = tensors[size_t(output)];
            if (inTensor.dims != outTensor.dims) {
                return reject(error, QStringLiteral("GELU shape mismatch"));
            }

            Operation op;
            op.kind = Operation::Gelu;
            op.inputs = {int(inputList[0])};
            op.output = int(output);
            operations.push_back(std::move(op));
        }
    }

    // Workspace with the constants copied once.
    model.tensorOffsets.resize(size_t(tensorCount));
    model.tensorCounts.resize(size_t(tensorCount));
    int offset = 0;
    for (quint32 k = 0; k < tensorCount; ++k) {
        model.tensorOffsets[size_t(k)] = offset;
        model.tensorCounts[size_t(k)] = tensors[size_t(k)].count;
        offset += tensors[size_t(k)].count;
    }
    model.values.assign(size_t(offset), 0.0f);
    for (quint32 k = 0; k < tensorCount; ++k) {
        const TensorInfo &tensor = tensors[size_t(k)];
        if (!tensor.constant) continue;
        float *destination = model.values.data() + model.tensorOffsets[size_t(k)];
        for (int i = 0; i < tensor.count; ++i) {
            float value = 0.0f;
            if (!buffer.f32(tensor.dataStart + 4 * quint64(i), value)) {
                return reject(error, QStringLiteral("buffer is out of range"));
            }
            destination[i] = value;
        }
    }

    model.inputIndex[0] = signatureInputs.value(QStringLiteral("r"));
    model.inputIndex[1] = signatureInputs.value(QStringLiteral("phi"));
    model.inputIndex[2] = signatureInputs.value(QStringLiteral("pressure"));
    model.inputIndex[3] = signatureInputs.value(QStringLiteral("tilt"));
    model.inputIndex[4] = signatureInputs.value(QStringLiteral("orientation"));
    model.outputIndex[0] = signatureOutputs.value(QStringLiteral("r"));
    model.outputIndex[1] = signatureOutputs.value(QStringLiteral("phi"));
    model.outputIndex[2] = signatureOutputs.value(QStringLiteral("pressure"));
    model.outputIndex[3] = signatureOutputs.value(QStringLiteral("z"));
    model.inputLength = KisTfliteMiniModel::Length;
    model.outputLength = KisTfliteMiniModel::Length;
    model.operationCount = int(operations.size());
    model.operations = std::move(operations);
    model.loaded = true;
    return true;
}

KisTfliteMiniModel::KisTfliteMiniModel()
    : m_d(new Private)
{
}

KisTfliteMiniModel::~KisTfliteMiniModel() = default;

bool KisTfliteMiniModel::load(const QByteArray &data, QString *error)
{
    std::unique_ptr<Private> next(new Private);
    if (!next->parse(data, error)) {
        return false;
    }
    next->sha256 = QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
    m_d = std::move(next);
    return true;
}

bool KisTfliteMiniModel::loadFile(const QString &filePath, QString *error)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return reject(error, QStringLiteral("cannot open model file"));
    }
    const QByteArray data = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return reject(error, QStringLiteral("cannot read model file"));
    }
    return load(data, error);
}

void KisTfliteMiniModel::run(const Input &input, Output &output) const
{
    output = Output();
    if (!m_d || !m_d->loaded) return;

    Private &d = *m_d;
    float *values = d.values.data();
    const float *inputs[5] = {
        input.r.data(),
        input.phi.data(),
        input.pressure.data(),
        input.tilt.data(),
        input.orientation.data()
    };
    const std::size_t lengths[5] = {Length, Length, Length, Length, Length};
    for (int k = 0; k < 5; ++k) {
        const int tensor = d.inputIndex[k];
        std::memcpy(values + d.tensorOffsets[size_t(tensor)],
                    inputs[k], lengths[k] * sizeof(float));
    }

    for (const Operation &op : d.operations) {
        if (op.kind == Operation::Concatenation) {
            float *destination = values + d.tensorOffsets[size_t(op.output)];
            int position = 0;
            for (int inputTensor : op.inputs) {
                const float *source = values + d.tensorOffsets[size_t(inputTensor)];
                const int count = d.tensorCounts[size_t(inputTensor)];
                std::memcpy(destination + position, source, size_t(count) * sizeof(float));
                position += count;
            }
        } else if (op.kind == Operation::FullyConnected) {
            const int inputTensor = op.inputs[0];
            const int weightTensor = op.inputs[1];
            const int biasTensor = op.inputs[2];
            const int outputTensor = op.output;
            const float *x = values + d.tensorOffsets[size_t(inputTensor)];
            const float *weight = values + d.tensorOffsets[size_t(weightTensor)];
            const float *bias = biasTensor >= 0
                ? values + d.tensorOffsets[size_t(biasTensor)]
                : nullptr;
            float *y = values + d.tensorOffsets[size_t(outputTensor)];
            const int inputDim = d.tensorCounts[size_t(inputTensor)];
            const int outputDim = d.tensorCounts[size_t(outputTensor)];
            for (int j = 0; j < outputDim; ++j) {
                const float *row = weight + size_t(j) * size_t(inputDim);
                float sum = bias ? bias[j] : 0.0f;
                for (int i = 0; i < inputDim; ++i) {
                    sum += row[i] * x[i];
                }
                y[j] = sum;
            }
        } else {
            const int inputTensor = op.inputs[0];
            const int outputTensor = op.output;
            const float *x = values + d.tensorOffsets[size_t(inputTensor)];
            float *y = values + d.tensorOffsets[size_t(outputTensor)];
            const int count = d.tensorCounts[size_t(outputTensor)];
            constexpr float inverseSqrtTwo = 0.70710678118654752440f;
            for (int i = 0; i < count; ++i) {
                const float value = x[i];
                y[i] = 0.5f * value * (1.0f + std::erff(value * inverseSqrtTwo));
            }
        }
    }

    float *outputs[4] = {
        output.r.data(),
        output.phi.data(),
        output.pressure.data(),
        output.z.data()
    };
    for (int k = 0; k < 4; ++k) {
        const int tensor = d.outputIndex[k];
        std::memcpy(outputs[k], values + d.tensorOffsets[size_t(tensor)],
                    sizeof(float) * Length);
    }
}

bool KisTfliteMiniModel::isLoaded() const
{
    return m_d && m_d->loaded;
}

int KisTfliteMiniModel::operationCount() const
{
    return m_d && m_d->loaded ? m_d->operationCount : 0;
}

int KisTfliteMiniModel::inputLength() const
{
    return m_d && m_d->loaded ? m_d->inputLength : 0;
}

int KisTfliteMiniModel::outputLength() const
{
    return m_d && m_d->loaded ? m_d->outputLength : 0;
}

QString KisTfliteMiniModel::sha256() const
{
    return m_d ? m_d->sha256 : QString();
}

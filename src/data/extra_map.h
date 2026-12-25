#pragma once
// A arena extra, que não existe no disco: 0700002a.bin é montado na memória a partir de uma
// fase do disco de quem joga (kExtraBase, de onde vêm as peles, armas e objetivos comuns) com o item principal
// trocado pelo mapa gerado. As animações são as da mesma fase.

#include <cstdint>
#include <string>

#include "core/binary.h"

namespace nf {

constexpr uint32_t kExtraLevel = 0x0700002a;
constexpr const char* kExtraBase = "07000026.bin";
// Chaves só do port para o menu: o nome, a descrição e a imagem não vêm do disco.
constexpr uint32_t kExtraNameLabel = 0x7f4c0001;
constexpr uint32_t kExtraDescriptionLabel = 0x7f4c0002;
constexpr uint32_t kExtraImage = 0x7f4c0003;

// O arquivo do disco que faz as vezes de "name" (sem distinguir maiúsculas), ou vazio se o nome não é desta arena.
std::string extra_source(const std::string& name);
// O pacote de kExtraBase vira o da arena; outro arquivo (as animações) passa como está.
Bytes build_extra_file(const std::string& name, Bytes source);

struct ExtraPicture {
    int width = 0, height = 0;
    Bytes rgba;
};
// A imagem do menu.
ExtraPicture extra_picture();

// Descompacta um fluxo deflate sem cabeçalho (RFC 1951) de tamanho conhecido; FormatError se não couber ou faltar.
Bytes inflate_raw(ByteView packed, size_t plain_size);

}  // namespace nf

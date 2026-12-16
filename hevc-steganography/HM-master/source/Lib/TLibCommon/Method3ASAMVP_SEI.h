/** \file     Method3ASAMVP_SEI.h
    \brief    Doplòková zpráva pro metodu 3C


    Slouží k pøesenesí metadat potøebných pro extrakci na úrovni GOP:
    - kolik bitù se do skupiny snímkù opravdu vložilo a adresy míst, kam šly

    Podle adres se sloty seøadí stejnì jako na kodéru
*/

#ifndef __METHOD3ASAMVP_SEI__
#define __METHOD3ASAMVP_SEI__

#include "SEI.h"

#include <cstdint>
#include <vector>

//! \ingroup TLibCommon
//! \{

struct SamvpGopSlots_SEI
{
    static const UChar UUID[16];                ///< Inikátní identifikátor
    static const UInt MAGIC = 0x334D414Du;      ///< Znaèka formátu. Bajty dají text MAM3
    static const UInt VERSION = 2;              ///< Verze projektu

    UInt    payload_bits_this_gop;          ///< Kolik bitù zprávy se do tohoto GOP opravdu vložilo
    std::vector<uint64_t> slot_keys;        ///< Klíèe slotù použitých metodou SAMVP

    SamvpGopSlots_SEI()
        : payload_bits_this_gop(0)
    {
    }

    /// Zapíše strukturu do posloupnosti bajtù, která pùjde do SEI - serializace
    Void serialize(std::vector<UChar>& out) const;

    /// Pøeète bajty zpìt - deserializace
    static Bool deserialize(const std::vector<UChar>& data, SamvpGopSlots_SEI& out);

    /// Mezi SEI zprávami snímku najde tu s tímto UUID a pøeète ji
    static Bool parseFromSEIMessages(SEIMessages& seiMessages, SamvpGopSlots_SEI& out);

    /// Vytvoøí SEI objekt, který HM vloží do videa
    SEIUserDataUnregistered* createUserDataSEI() const;
};

//! \}

#endif // __METHOD3ASAMVP_SEI__

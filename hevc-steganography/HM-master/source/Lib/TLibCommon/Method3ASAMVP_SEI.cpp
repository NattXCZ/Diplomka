/** \file     Method3ASAMVP_SEI.cpp
    \brief    Zápis a ètení doplòkové zprávy metody 3 


    V GOP-level metodì je potøeba pøenést pomocná metadata aby extrakce probìhla deterministicky a ve stejném poøadí jako pøi vkládání
*/

#include "Method3ASAMVP_SEI.h"

#include <cstring>

//! \ingroup TLibCommon
//! \{

// 16 bajtù, podle kterıch dekodér pozná zprávu metody 3 mezi jinımi SEI
// Text v bajtech je: SAM, pak HM3, ASAM, VPS a nakonec bajt 0x01 ( inspirace z názvu metody ASAMVP)
const UChar SamvpGopSlots_SEI::UUID[16] = {
    0x3A, 0x53, 0x41, 0x4D, 0x03, 0x48, 0x4D, 0x33,
    0x41, 0x53, 0x41, 0x4D, 0x56, 0x50, 0x53, 0x01
};

namespace
{
    // Zápis 32bit èísla  (LE = little-endian)
    Void xAppendU32LE(std::vector<UChar>& out, UInt val)
    {
        // push_back pøidá hodnotu na konec pole out
        // >> bitovı posun
        // 0xFF je binárnì 8 jednièek  a to & 0xFF vynuluje vyšší bity
        out.push_back((UChar)(val & 0xFF));
        out.push_back((UChar)((val >> 8) & 0xFF));
        out.push_back((UChar)((val >> 16) & 0xFF));
        out.push_back((UChar)((val >> 24) & 0xFF));
    }

    // Zápis 64bit bitové adresy slotu (LE = little-endian)
    Void xAppendU64LE(std::vector<UChar>& out, uint64_t val)
    {
        for (int i = 0; i < 8; i++)
        {
            out.push_back((UChar)((val >> (8 * i)) & 0xFF));
        }
    }

    // Ètení 32bit èísla
    Bool xReadU32LE(const UChar*& p, const UChar* end, UInt& val)
    {
        if (p + 4 > end)
        {
            return false;
        }

        val = (UInt)p[0] | ((UInt)p[1] << 8) | ((UInt)p[2] << 16) | ((UInt)p[3] << 24);
        p += 4;

        return true;
    }

    // Ètení 64bit èísla
    Bool xReadU64LE(const UChar*& p, const UChar* end, uint64_t& val)
    {
        if (p + 8 > end)
        {
            return false;
        }

        val = 0;
        for (int i = 0; i < 8; i++)
        {
            val |= (static_cast<uint64_t>(p[i]) << (8 * i));
        }

        p += 8;

        return true;
    }

} // namespace


// Sloí bajty: znaèka, verze, tøi nuly, délka zprávy, poèet adres a pak adresy
// Adresa má 8 bajtù, nejniší bajt první
Void SamvpGopSlots_SEI::serialize(std::vector<UChar>& out) const
{
    out.clear();

    // Hlavièka: znaèka, verze a tøi nulové bajty ( rezerva)
    xAppendU32LE(out, MAGIC);
    out.push_back((UChar)VERSION);
    out.push_back(0);
    out.push_back(0);
    out.push_back(0);

    // Délka vloené zprávy v tomhle GOP a poèet adres, které za ní následují
    xAppendU32LE(out, payload_bits_this_gop);
    xAppendU32LE(out, static_cast<UInt>(slot_keys.size()));

    // Adresy míst, kam šel bit
    for (size_t i = 0; i < slot_keys.size(); i++)
    {
        xAppendU64LE(out, slot_keys[i]);
    }
}

// Pøeète bajty zpìt. Cizí znaèka, jiná verze nebo chybìjící adresa vrátí false
Bool SamvpGopSlots_SEI::deserialize(const std::vector<UChar>& data, SamvpGopSlots_SEI& out)
{
    const UChar* p = data.empty() ? NULL : &data[0];
    const UChar* end = p + data.size();
    if (p == NULL)
    {
        return false;
    }

    // Znaèka musí sedìt. Jiná SEI zpráva se odmítne
    UInt magic = 0;
    if (!xReadU32LE(p, end, magic) || magic != MAGIC)
    {
        return false;
    }

    // Ovìøení verze, jiná se odmítne
    if (p >= end)
    {
        return false;
    }
    const UInt version = *p++;
    if (version != VERSION)
    {
        return false;
    }

    // Pøeskoèení tøí rezervovanıch bajtù
    if (p + 3 > end)
    {
        return false;
    }
    p += 3;

    // Kolik bitù zprávy se do tohoto GOP vloilo. Dekoder podle toho ví, kde zpráva konèí
    UInt payloadBits = 0;
    if (!xReadU32LE(p, end, payloadBits))
    {
        return false;
    }
    out.payload_bits_this_gop = payloadBits;

    // Kolik adres míst následuje
    UInt numKeys = 0;
    if (!xReadU32LE(p, end, numKeys))
    {
        return false;
    }

    // Naètení adres míst
    out.slot_keys.clear();
    out.slot_keys.reserve(numKeys);

    for (UInt i = 0; i < numKeys; i++)
    {
        uint64_t key = 0;
        if (!xReadU64LE(p, end, key))
        {
            return false;
        }
        out.slot_keys.push_back(key);
    }
    return true;
}

// Najde doplòkovou zprávu s UUID metody 3 a pøeète ji
Bool SamvpGopSlots_SEI::parseFromSEIMessages(SEIMessages& seiMessages, SamvpGopSlots_SEI& out)
{
    // Projde SEI zprávy snímku a vezme tu, její UUID patøí metodì 3
    SEIMessages udSeis = getSeisByType(seiMessages, SEI::USER_DATA_UNREGISTERED);
    for (SEIMessages::iterator it = udSeis.begin(); it != udSeis.end(); ++it)
    {
        const SEIUserDataUnregistered* ud = static_cast<const SEIUserDataUnregistered*>(*it);
        if (memcmp(ud->m_uuid_iso_iec_11578, UUID, 16) != 0)
        {
            continue;
        }
        
        // UUID sedí, take se bajty pøeètou do struktury
        return deserialize(ud->m_userData, out);
    }
    return false;
}

// Pøipraví objekt pro HM. Pamì pak uvolní seznam SEI v kodéru
SEIUserDataUnregistered* SamvpGopSlots_SEI::createUserDataSEI() const
{
    // Struktura se pøevede na bajty
    std::vector<UChar> payload;
    serialize(payload);

    // new -> objekt pøevezme seznam SEI v HM a pozdìji ho smae
    SEIUserDataUnregistered* sei = new SEIUserDataUnregistered();
    memcpy(sei->m_uuid_iso_iec_11578, UUID, 16);
    sei->m_userData = payload;

    return sei;
}

//! \}

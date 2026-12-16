/** \file     Method2AIPM_SEI.cpp
    \brief    Zápis a ètení SEI metody 2A


    Do videa se uloží jen to, co dekodér k pøeètení zprávy potøebuje:
        poèet bitù v každém kanálu a délka druhé LSB vrstvy
*/

#include "Method2AIPM_SEI.h"

#include <cstring>

//! \ingroup TLibCommon
//! \{



// 16 bajtù, podle kterých dekodér pozná zprávu metody 2A mezi jinými SEI
// Text v bajtech je *IPM, pak HM2, AIPM, CVR a nakonec bajt 0x01 jako verze
const UChar CoverIPM_SEI::UUID[16] = {
    0x2A, 0x49, 0x50, 0x4D, 0x01, 0x48, 0x4D, 0x32,
    0x41, 0x49, 0x50, 0x4D, 0x43, 0x56, 0x52, 0x01
};

namespace
{
    // Zapíše 32bitové èíslo. Nejdøív nejnižší bajt, aby poøadí vyšlo stejnì i jinde
    Void xAppendU32LE(std::vector<UChar>& out, UInt val)
    {
        out.push_back((UChar)(val & 0xFF));
        out.push_back((UChar)((val >> 8) & 0xFF));
        out.push_back((UChar)((val >> 16) & 0xFF));
        out.push_back((UChar)((val >> 24) & 0xFF));
    }

    // Pøeète 32bitové èíslo. Když už v datech nejsou 4 bajty, vrátí false a nic nepøeskoèí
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

} // namespace



// Složí bajty v požadovaném poøadí - dekoder ète ve stejném poøadí
Void CoverIPM_SEI::serialize(std::vector<UChar>& out) const
{
    out.clear();

    // Hlavièka: znaèka IPM2, verze a tøi nulové bajty (což je rezerva)
    xAppendU32LE(out, MAGIC);
    out.push_back((UChar)VERSION);
    out.push_back(0);
    out.push_back(0);
    out.push_back(0);

    // Kolik bitù zprávy bylo vloženo do každého izolovaného kanálu (1, 2 a 3)
    // Dekodér podle toho ví, kde která èást zprávy konèí
    for (UInt k = 0; k < 3; k++)
    {
        xAppendU32LE(out, payload_bits_per_ch[k]);
    }

    // Kolik z nich je ve 2. LSB vrstvì 
    for (UInt k = 0; k < 3; k++)
    {
        xAppendU32LE(out, layer1_bits_per_ch[k]);
    }
}

// Pøeète bajty. Pøi cizí znaèce, jiné verzi nebo useknutém konci vrátí false
Bool CoverIPM_SEI::deserialize(const std::vector<UChar>& data, CoverIPM_SEI& out)
{
    const UChar* p = data.empty() ? NULL : &data[0];
    const UChar* end = p + data.size();
    if (p == NULL)
    {
        return false;
    }


    // Ovìøení znaèky MAGIC
    UInt magic = 0;
    if (!xReadU32LE(p, end, magic) || magic != MAGIC)
    {
        return false;
    }

    // Kontrola verze - neznámou verzi radìji odmítne
    if (p >= end)
    {
        return false;
    }

    const UInt version = *p++;

    if (version != VERSION)
    {
        return false;
    }

    // Pøeskoèení rezervovaných bajtù
    if (p + 3 > end)
    {
        return false;
    }
    p += 3;

    // Naètení délky zprávy pro každý izolovaný kanál
    for (UInt k = 0; k < 3; k++)
    {
        UInt mk = 0;
        if (!xReadU32LE(p, end, mk))
        {
            return false;
        }
        out.payload_bits_per_ch[k] = mk;
    }

    for (UInt k = 0; k < 3; k++)
    {
        UInt mk = 0;
        if (!xReadU32LE(p, end, mk))
        {
            return false;
        }
        out.layer1_bits_per_ch[k] = mk;
    }

    return true;

}

// Vezme doplòkové SEI zprávy a mezi nimi tu, jejíž 16 bajtù sedí s UUID metody 2A
Bool CoverIPM_SEI::parseFromSEIMessages(SEIMessages& seiMessages, CoverIPM_SEI& out)
{
    // Projde doplòkové SEI zprávy snímku a vezme tu, jejíž UUID patøí metodì 2A
    SEIMessages udSeis = getSeisByType(seiMessages, SEI::USER_DATA_UNREGISTERED);
    for (SEIMessages::iterator it = udSeis.begin(); it != udSeis.end(); ++it)
    {
        const SEIUserDataUnregistered* ud = static_cast<const SEIUserDataUnregistered*>(*it);
        if (memcmp(ud->m_uuid_iso_iec_11578, UUID, 16) != 0)
        {
            continue;
        }

        return deserialize(ud->m_userData, out);
    }
    return false;
}

// Pøipraví objekt, který HM vloží do snímku
SEIUserDataUnregistered* CoverIPM_SEI::createUserDataSEI() const
{
    // Struktura se pøevede na bajty.
    std::vector<UChar> payload;
    serialize(payload);

    // Vytvoøení SEI objektu a naplnìní identifikátoru + dat
    SEIUserDataUnregistered* sei = new SEIUserDataUnregistered(); // new protože objekt pøevezme seznam SEI a pozdìji ho smaže
    memcpy(sei->m_uuid_iso_iec_11578, UUID, 16);
    sei->m_userData = payload;
    return sei;
}

//! \}

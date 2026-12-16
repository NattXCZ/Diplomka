/** \file     stc_hm_api.h
    \brief    C++ rozhraní (wrapper) nad oficiální vícevrstvou knihovnou STC
              (Filler, Judas, Fridrich, IEEE TIFS 2011) pro integraci do HM.

*/

#ifndef __STC_HM_API__
#define __STC_HM_API__

#include <cstddef>
#include <cstdint>
#include <vector>

namespace stc_ref
{

    /// Výchozí výška submatice H
    static const uint32_t DEFAULT_HEIGHT = 10;

    /// Výchozí poèet pokusù pøi hledání optimální cesty møížkou
    static const uint32_t DEFAULT_TRIALS = 10;

	/// Výsledek vkládání binární zprávy pomocí vícevrstvé PM1
    struct Pm1EmbedResult
    {
        bool                 ok;
        std::vector<int>     stego;
        uint32_t             num_msg_bits[2];
        uint32_t             embedded_bits;
        float                distortion;
    };

	/// Výsledek vkládání binární zprávy pomocí STC
    struct BinaryEmbedResult
    {
        bool                    ok;
        std::vector<uint8_t>    stego;
        double                  distortion;
    };

    // Vloží tajnou zprávu do celoèíselných nosièù s úpravou nejvýše o +/-1 
    Pm1EmbedResult pm1_embed(const std::vector<int>& cover,
                             const std::vector<float>& costs3,
                             const std::vector<uint8_t>& message,
                             uint32_t height = DEFAULT_HEIGHT);

    // Extrahuje tajnou zprávu z vícevrstvého PM1 stego vektoru
    std::vector<uint8_t> ml_extract(const std::vector<int>& stego,
                                    const uint32_t num_msg_bits[2],
                                    uint32_t height = DEFAULT_HEIGHT);

    /// Vrátí teoretickou maximální kapacitu vkládání (v bitech) pro PM1 se dvìma vrstvami
    inline std::size_t max_pm1_payload(std::size_t coverN)
    {
        return coverN * 2;
    }

    // Vloží tajnou zprávu pomocí binárního STC
    BinaryEmbedResult binary_embed(const std::vector<uint8_t>& cover,
                                   const std::vector<double>& costs,
                                   const std::vector<uint8_t>& message,
                                   uint32_t height = DEFAULT_HEIGHT);

    // Extrahuje tajnou zprávu z binárního stego vektoru(výpoèet  H*y)
    std::vector<uint8_t> binary_extract(const std::vector<uint8_t>& stego,
                                        std::size_t messageLength,
                                        uint32_t height = DEFAULT_HEIGHT);

    /// Vrátí teoretickou maximální kapacitu vkládání (v bitech)
    inline std::size_t max_binary_payload(std::size_t coverN)
    {
        return coverN;
    }

    // Urèí bezpeènou efektivní výšku submatice H pro krátké zprávy
    inline uint32_t effective_binary_height(std::size_t messageLength, uint32_t height)
    {
        if (height == 0)
        {
            return 0;
        }
        if (messageLength > 0 && messageLength < height)
        {
            return static_cast<uint32_t>(messageLength);
        }
        return height;
    }

} // namespace stc_ref

#endif

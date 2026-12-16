"""
Metadata a popisy implementovaných steganografických metod pro GUI.
"""

# Názvy metod v pořadí odpovídajícím rozbalovacím nabídkám v GUI
METHOD_NAMES = [
    "Metoda DCT/DST",
    "Metoda IPM",
    "Metoda A-SAMVP",
]

# Popisy metod zobrazované v obrazovce "Informace o metodách"
METHOD_DESCRIPTIONS = [
    {
        "title": "Metoda M1: DCT/DST – transformační koeficienty",
        "desc": (
            "Transformační doména (Chang et al., přepínač -dh 1).\n\n"
            "Vkládá tajnou zprávu do parity vybraných nenulových kvantovaných "
            "koeficientů (QDCT/QDST) jasového rezidua v intra kódovaných snímcích "
            "(jednotky TU o velikosti 4x4 a 8x8).\n\n"
            "Podle intra predikčních módů sousedních bloků zařadí jednotku do "
            "případu propagace chyb (Case 1–5) a uplatní kompenzační vzory, aby "
            "chráněné hraniční pixely zůstaly beze změny a chyba se nešířila.\n\n"
            "Využívá konfiguraci encoder_intra_main.cfg (jediný průchod snímkem, "
            "parametr GOP se nenastavuje)."
        ),
    },
    {
        "title": "Metoda M2a: IPM – intra predikční módy",
        "desc": (
            "Intra predikční doména (Wang et al., přepínač -dh 2).\n\n"
            "Skrývá informaci do volby intra predikčního módu (IPM) jasových "
            "predikčních jednotek (PU) v intra snímcích: ponecháním původního "
            "režimu, nebo posunem o ±1 na úhlového souseda.\n\n"
            "Jednotky jsou rozděleny do tří izolovaných kanálů, aby nedošlo k narušení "
            "kontextu MPM sousedních bloků. Využívá dvouprůchodové kódování intra "
            "snímku a vícemodové syndromové kódování STC.\n\n"
            "Využívá konfiguraci encoder_intra_main.cfg (parametr GOP se nenastavuje)."
        ),
    },
    {
        "title": "Metoda M3c: A-SAMVP – AMVP index",
        "desc": (
            "Inter predikční doména (Liu et al., přepínač -dh 3).\n\n"
            "Nosičem je index kandidáta AMVP (0 nebo 1) u inter predikčních jednotek "
            "(PU) mimo režim merge. Při změně indexu se současně přepočte rozdílový "
            "vektor MVD tak, aby výsledný pohybový vektor zůstal zachován.\n\n"
            "Využívá dvouprůchodové zpracování skupiny snímků (GOP) a binární STC.\n\n"
            "Využívá konfiguraci encoder_lowdelay_P_main.cfg s pevnou velikostí "
            "GOP = 8. Počet kódovaných snímků volte jako násobek 8 (např. 8, 16, 24 nebo 48)."

        ),
    },
]

# Převodní tabulka mezi indexem položky v GUI (0, 1, 2) a hodnotou přepínače -dh (1, 2, 3)
HM_DH_MAP = {
    0: 1,
    1: 2,
    2: 3,
}


def hm_method_id(gui_index):
    """Převede index metody z uživatelského rozhraní na odpovídající parametr -dh pro HM."""
    return HM_DH_MAP.get(gui_index)

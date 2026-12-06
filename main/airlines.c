#include "airlines.h"

#include <string.h>

/* Common airlines by ICAO code. Anything not listed falls back to the operator name from adsb.fi. */
static const struct {
    char code[4];
    const char *name;
} AIRLINES[] = {
    { "AAL", "American Airlines" }, { "ACA", "Air Canada" },       { "AEA", "Air Europa" },
    { "AEE", "Aegean" },            { "AFL", "Aeroflot" },         { "AFR", "Air France" },
    { "AHY", "Azerbaijan Airlines" }, { "AIC", "Air India" },      { "AMX", "Aeromexico" },
    { "ANA", "All Nippon Airways" }, { "ANE", "Air Nostrum" },     { "ASA", "Alaska Airlines" },
    { "ASL", "Air Serbia" },        { "AUA", "Austrian" },         { "AVA", "Avianca" },
    { "BAW", "British Airways" },   { "BCS", "DHL (EAT Leipzig)" }, { "BEL", "Brussels Airlines" },
    { "BOX", "AeroLogic" },         { "BTI", "airBaltic" },        { "CAL", "China Airlines" },
    { "CCA", "Air China" },         { "CES", "China Eastern" },    { "CFG", "Condor" },
    { "CHH", "Hainan Airlines" },   { "CLH", "Lufthansa CityLine" }, { "CLX", "Cargolux" },
    { "CPA", "Cathay Pacific" },    { "CSA", "Czech Airlines" },   { "CSN", "China Southern" },
    { "CTN", "Croatia Airlines" },  { "DAL", "Delta" },            { "DHK", "DHL Air UK" },
    { "DLA", "Air Dolomiti" },      { "DLH", "Lufthansa" },        { "EIN", "Aer Lingus" },
    { "EJU", "easyJet Europe" },    { "ELY", "El Al" },            { "ENT", "Enter Air" },
    { "ETD", "Etihad" },            { "ETH", "Ethiopian" },        { "EVA", "EVA Air" },
    { "EWG", "Eurowings" },         { "EXS", "Jet2" },             { "EZS", "easyJet Switzerland" },
    { "EZY", "easyJet" },           { "FDB", "flydubai" },         { "FDX", "FedEx" },
    { "FFT", "Frontier" },          { "FIN", "Finnair" },          { "GEC", "Lufthansa Cargo" },
    { "GFA", "Gulf Air" },          { "GIA", "Garuda Indonesia" }, { "HVN", "Vietnam Airlines" },
    { "IBE", "Iberia" },            { "IBS", "Iberia Express" },   { "ICE", "Icelandair" },
    { "ITY", "ITA Airways" },       { "JAL", "Japan Airlines" },   { "JBU", "JetBlue" },
    { "KAC", "Kuwait Airways" },    { "KAL", "Korean Air" },       { "KLC", "KLM Cityhopper" },
    { "KLM", "KLM" },               { "KZR", "Air Astana" },       { "LAN", "LATAM" },
    { "LDM", "Lauda Europe" },      { "LGL", "Luxair" },           { "LOT", "LOT Polish Airlines" },
    { "LZB", "Bulgaria Air" },      { "MAS", "Malaysia Airlines" }, { "MEA", "Middle East Airlines" },
    { "MSR", "EgyptAir" },          { "NAX", "Norwegian" },        { "NKS", "Spirit" },
    { "OAL", "Olympic Air" },       { "OMA", "Oman Air" },         { "PAL", "Philippine Airlines" },
    { "PGT", "Pegasus" },           { "PIA", "Pakistan International" }, { "QFA", "Qantas" },
    { "QTR", "Qatar Airways" },     { "RAM", "Royal Air Maroc" },  { "RJA", "Royal Jordanian" },
    { "ROT", "TAROM" },             { "RYR", "Ryanair" },          { "RYS", "Buzz" },
    { "SAS", "SAS" },               { "SIA", "Singapore Airlines" }, { "SVA", "Saudia" },
    { "SWA", "Southwest" },         { "SWR", "Swiss" },            { "SXS", "SunExpress" },
    { "TAP", "TAP Air Portugal" },  { "THA", "Thai Airways" },     { "THY", "Turkish Airlines" },
    { "TKJ", "AJet" },              { "TOM", "TUI Airways" },      { "TRA", "Transavia" },
    { "TVF", "Transavia France" },  { "TVS", "Smartwings" },       { "UAE", "Emirates" },
    { "UAL", "United" },            { "UPS", "UPS" },              { "VLG", "Vueling" },
    { "VOE", "Volotea" },           { "WJA", "WestJet" },          { "WMT", "Wizz Air Malta" },
    { "WUK", "Wizz Air UK" },       { "WZZ", "Wizz Air" },
};

const char *airline_name(const char *icao)
{
    for (size_t i = 0; i < sizeof(AIRLINES) / sizeof(AIRLINES[0]); i++) {
        if (strcmp(AIRLINES[i].code, icao) == 0) return AIRLINES[i].name;
    }
    return NULL;
}

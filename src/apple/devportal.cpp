#include "apple/devportal.h"
#include "rt/encoding.h"
#include "rt/log.h"
#include "rt/time.h"

namespace apple
{

static const char * const ServicesBase    = "https://developerservices2.apple.com/services/QH65B2/";
static const char * const ClientId        = "XABBG36SBA";
static const char * const ProtocolVersion = "QH65B2";

static rt::Error
PortalError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Auth, what);
}

DevPortal::DevPortal () :
    adsid (), token (), anisette (nullptr)
{
}

rt::Result<fmt::Plist>
DevPortal::Call (rt::StrView action, fmt::Plist parameters)
{
    rt::Result<AnisetteData>      anisette_data;
    net::HttpRequest              request;
    rt::String                    xml;
    rt::String                    request_id;
    rt::Result<net::HttpResponse> response;
    rt::Result<fmt::Plist>        reply;
    i64                           code;
    rt::StrView                   message;
    rt::String                    prefix;

    anisette_data = anisette->Fetch ();
    if (anisette_data.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (anisette_data.error);
    }
    request_id = RandomUuid ();
    parameters.Set ("clientId", fmt::Plist::MakeString (ClientId));
    parameters.Set ("protocolVersion", fmt::Plist::MakeString (ProtocolVersion));
    parameters.Set ("requestId", fmt::Plist::MakeString (request_id.View ()));
    xml            = fmt::WritePlistXml (parameters);
    request.method = rt::String::From ("POST");
    request.url    = rt::String::Format ("%s%.*s?clientId=%s", ServicesBase, (int) action.size, action.data, ClientId);
    request.body   = rt::BytesFrom (xml.CStr (), xml.Size ());
    request.headers.Set ("Content-Type", "text/x-xml-plist");
    request.headers.Set ("User-Agent", "Xcode");
    request.headers.Set ("Accept", "text/x-xml-plist");
    request.headers.Set ("Accept-Language", "en-us");
    AddClientAppHeaders (&request.headers);
    request.headers.Set ("X-Apple-I-Identity-Id", adsid.View ());
    request.headers.Set ("X-Apple-GS-Token", token.View ());
    anisette_data.value.AddHeaders (&request.headers, true);
    response = net::HttpSend (request);
    if (response.Failed ())
    {
        return rt::Result<fmt::Plist>::Fail (response.error);
    }
    if (response.value.status == 401 || response.value.status == 403)
    {
        return rt::Result<fmt::Plist>::Fail (PortalError ("Apple rejected the session; sign in again"));
    }
    reply = fmt::ParsePlist (response.value.body.Data (), response.value.body.Size ());
    if (reply.Failed ())
    {
        prefix = rt::HexEncode (response.value.body.Data (), response.value.body.Size () < 16 ? response.value.body.Size () : 16);
        rt::LogWarn ("developer services %.*s: HTTP %d, unreadable body (Content-Type %.*s, Content-Encoding %.*s, %zu bytes, starts %s)", (int) action.size, action.data, response.value.status, (int) response.value.headers.Get ("Content-Type").size, response.value.headers.Get ("Content-Type").data, (int) response.value.headers.Get ("Content-Encoding").size, response.value.headers.Get ("Content-Encoding").data, response.value.body.Size (), prefix.CStr ());
        return rt::Result<fmt::Plist>::Fail (PortalError ("unexpected reply from Apple's developer services"));
    }
    code = reply.value.GetInteger ("resultCode", -1);
    if (code != 0)
    {
        message = reply.value.GetString ("userString");
        if (message.Empty ())
        {
            message = reply.value.GetString ("resultString");
        }
        rt::LogError ("developer services %.*s failed (%lld): %.*s", (int) action.size, action.data, (long long) code, (int) message.size, message.data);
        if (code == ResultMaxAppIds)
        {
            return rt::Result<fmt::Plist>::Fail (rt::MakeError (rt::ErrorKind::Auth, "free accounts can create only 10 App IDs per 7 days; reuse an existing app or wait"));
        }
        // Keep the code so callers can react to specific failures.
        return rt::Result<fmt::Plist>::Fail (rt::Error{rt::ErrorKind::Auth, (i32) code, "Apple's developer services refused the request"});
    }
    return reply;
}

static fmt::Plist
TeamParameters (rt::StrView team)
{
    fmt::Plist parameters;

    parameters = fmt::Plist::MakeDict ();
    parameters.Set ("teamId", fmt::Plist::MakeString (team));
    return parameters;
}

rt::Result<rt::Vec<Team>>
DevPortal::ListTeams ()
{
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     teams;
    const fmt::Plist *     entry;
    const fmt::Plist *     memberships;
    rt::Vec<Team>          out;
    Team                   team;
    usize                  i;
    usize                  j;

    reply = Call ("listTeams.action", fmt::Plist::MakeDict ());
    if (reply.Failed ())
    {
        return rt::Result<rt::Vec<Team>>::Fail (reply.error);
    }
    teams = reply.value.Get ("teams");
    for (i = 0; teams != nullptr && i < teams->Count (); i++)
    {
        entry        = teams->At (i);
        team.id      = rt::String::From (entry->GetString ("teamId"));
        team.name    = rt::String::From (entry->GetString ("name"));
        team.type    = rt::String::From (entry->GetString ("type"));
        team.is_free = false;
        memberships  = entry->Get ("memberships");
        for (j = 0; memberships != nullptr && j < memberships->Count (); j++)
        {
            if (memberships->At (j)->GetString ("name").Find ("Free") >= 0)
            {
                team.is_free = true;
            }
        }
        out.Push (rt::Move (team));
    }
    return rt::Result<rt::Vec<Team>>::Ok (rt::Move (out));
}

rt::Result<rt::Vec<RegisteredDevice>>
DevPortal::ListDevices (rt::StrView team)
{
    rt::Result<fmt::Plist>    reply;
    const fmt::Plist *        devices;
    rt::Vec<RegisteredDevice> out;
    RegisteredDevice          device;
    usize                     i;

    reply = Call ("ios/listDevices.action", TeamParameters (team));
    if (reply.Failed ())
    {
        return rt::Result<rt::Vec<RegisteredDevice>>::Fail (reply.error);
    }
    devices = reply.value.Get ("devices");
    for (i = 0; devices != nullptr && i < devices->Count (); i++)
    {
        device.id   = rt::String::From (devices->At (i)->GetString ("deviceId"));
        device.udid = rt::String::From (devices->At (i)->GetString ("deviceNumber"));
        device.name = rt::String::From (devices->At (i)->GetString ("name"));
        out.Push (rt::Move (device));
    }
    return rt::Result<rt::Vec<RegisteredDevice>>::Ok (rt::Move (out));
}

rt::Status
DevPortal::AddDevice (rt::StrView team, rt::StrView udid, rt::StrView name)
{
    fmt::Plist             parameters;
    rt::Result<fmt::Plist> reply;

    parameters = TeamParameters (team);
    parameters.Set ("deviceNumber", fmt::Plist::MakeString (udid));
    parameters.Set ("name", fmt::Plist::MakeString (name));
    reply = Call ("ios/addDevice.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    return rt::Status::Ok ();
}

rt::Result<rt::Vec<DevelopmentCertificate>>
DevPortal::ListCertificates (rt::StrView team)
{
    rt::Result<fmt::Plist>          reply;
    const fmt::Plist *              certificates;
    const fmt::Plist *              entry;
    const rt::Bytes *               content;
    rt::Vec<DevelopmentCertificate> out;
    DevelopmentCertificate          certificate;
    usize                           i;

    reply = Call ("ios/listAllDevelopmentCerts.action", TeamParameters (team));
    if (reply.Failed ())
    {
        return rt::Result<rt::Vec<DevelopmentCertificate>>::Fail (reply.error);
    }
    certificates = reply.value.Get ("certificates");
    for (i = 0; certificates != nullptr && i < certificates->Count (); i++)
    {
        entry                     = certificates->At (i);
        certificate.id            = rt::String::From (entry->GetString ("certificateId"));
        certificate.serial_number = rt::String::From (entry->GetString ("serialNumber"));
        certificate.name          = rt::String::From (entry->GetString ("name"));
        certificate.machine_name  = rt::String::From (entry->GetString ("machineName"));
        certificate.machine_id    = rt::String::From (entry->GetString ("machineId"));
        content                   = entry->GetData ("certContent");
        certificate.der           = content != nullptr ? rt::BytesClone (*content) : rt::Bytes ();
        out.Push (rt::Move (certificate));
    }
    return rt::Result<rt::Vec<DevelopmentCertificate>>::Ok (rt::Move (out));
}

rt::Result<rt::String>
DevPortal::SubmitCsr (rt::StrView team, rt::StrView csr_pem, rt::StrView machine_id, rt::StrView machine_name)
{
    fmt::Plist             parameters;
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     request;
    rt::StrView            serial;

    parameters = TeamParameters (team);
    parameters.Set ("csrContent", fmt::Plist::MakeString (csr_pem));
    parameters.Set ("machineId", fmt::Plist::MakeString (machine_id));
    parameters.Set ("machineName", fmt::Plist::MakeString (machine_name));
    reply = Call ("ios/submitDevelopmentCSR.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Result<rt::String>::Fail (reply.error);
    }
    request = reply.value.Get ("certRequest");
    serial  = request != nullptr ? request->GetString ("serialNumber") : rt::StrView ();
    if (serial.Empty () && request != nullptr)
    {
        serial = request->GetString ("serialNum");
    }
    if (serial.Empty ())
    {
        return rt::Result<rt::String>::Fail (PortalError ("Apple accepted the certificate request but returned no serial number"));
    }
    return rt::Result<rt::String>::Ok (rt::String::From (serial));
}

rt::Status
DevPortal::RevokeCertificate (rt::StrView team, rt::StrView serial_number)
{
    fmt::Plist             parameters;
    rt::Result<fmt::Plist> reply;

    parameters = TeamParameters (team);
    parameters.Set ("serialNumber", fmt::Plist::MakeString (serial_number));
    reply = Call ("ios/revokeDevelopmentCert.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    return rt::Status::Ok ();
}

static AppId
AppIdFromPlist (const fmt::Plist & entry)
{
    AppId              app;
    const fmt::Plist * features;
    const fmt::Plist * expiration;

    app.id         = rt::String::From (entry.GetString ("appIdId"));
    app.identifier = rt::String::From (entry.GetString ("identifier"));
    app.name       = rt::String::From (entry.GetString ("name"));
    features       = entry.Get ("features");
    app.features   = features != nullptr ? features->Clone () : fmt::Plist::MakeDict ();
    expiration     = entry.Get ("expirationDate");
    app.expiration = expiration != nullptr && expiration->Is (fmt::PlistType::Date) ? (i64) expiration->real + rt::AppleEpochOffset : 0;
    return app;
}

rt::Result<rt::Vec<AppId>>
DevPortal::ListAppIds (rt::StrView team)
{
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     app_ids;
    rt::Vec<AppId>         out;
    usize                  i;

    reply = Call ("ios/listAppIds.action", TeamParameters (team));
    if (reply.Failed ())
    {
        return rt::Result<rt::Vec<AppId>>::Fail (reply.error);
    }
    app_ids = reply.value.Get ("appIds");
    for (i = 0; app_ids != nullptr && i < app_ids->Count (); i++)
    {
        out.Push (AppIdFromPlist (*app_ids->At (i)));
    }
    return rt::Result<rt::Vec<AppId>>::Ok (rt::Move (out));
}

rt::Result<AppId>
DevPortal::AddAppId (rt::StrView team, rt::StrView identifier, rt::StrView name)
{
    fmt::Plist             parameters;
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     app_id;

    parameters = TeamParameters (team);
    parameters.Set ("identifier", fmt::Plist::MakeString (identifier));
    parameters.Set ("name", fmt::Plist::MakeString (name));
    reply = Call ("ios/addAppId.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Result<AppId>::Fail (reply.error);
    }
    app_id = reply.value.Get ("appId");
    if (app_id == nullptr)
    {
        return rt::Result<AppId>::Fail (PortalError ("Apple did not return the new App ID"));
    }
    return rt::Result<AppId>::Ok (AppIdFromPlist (*app_id));
}

rt::Status
DevPortal::UpdateAppIdFeatures (rt::StrView team, rt::StrView app_id, const fmt::Plist & features)
{
    fmt::Plist             parameters;
    rt::Result<fmt::Plist> reply;
    usize                  i;

    parameters = TeamParameters (team);
    parameters.Set ("appIdId", fmt::Plist::MakeString (app_id));
    for (i = 0; i < features.keys.Size (); i++)
    {
        parameters.Set (features.keys[i].View (), features.items[i].Clone ());
    }
    reply = Call ("ios/updateAppId.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    return rt::Status::Ok ();
}

rt::Status
DevPortal::DeleteAppId (rt::StrView team, rt::StrView app_id)
{
    fmt::Plist             parameters;
    rt::Result<fmt::Plist> reply;

    parameters = TeamParameters (team);
    parameters.Set ("appIdId", fmt::Plist::MakeString (app_id));
    reply = Call ("ios/deleteAppId.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    return rt::Status::Ok ();
}

rt::Result<rt::Vec<AppGroup>>
DevPortal::ListAppGroups (rt::StrView team)
{
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     groups;
    rt::Vec<AppGroup>      out;
    AppGroup               group;
    usize                  i;

    reply = Call ("ios/listApplicationGroups.action", TeamParameters (team));
    if (reply.Failed ())
    {
        return rt::Result<rt::Vec<AppGroup>>::Fail (reply.error);
    }
    groups = reply.value.Get ("applicationGroupList");
    for (i = 0; groups != nullptr && i < groups->Count (); i++)
    {
        group.id         = rt::String::From (groups->At (i)->GetString ("applicationGroup"));
        group.identifier = rt::String::From (groups->At (i)->GetString ("identifier"));
        group.name       = rt::String::From (groups->At (i)->GetString ("name"));
        out.Push (rt::Move (group));
    }
    return rt::Result<rt::Vec<AppGroup>>::Ok (rt::Move (out));
}

rt::Result<AppGroup>
DevPortal::AddAppGroup (rt::StrView team, rt::StrView identifier, rt::StrView name)
{
    fmt::Plist             parameters;
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     entry;
    AppGroup               group;

    parameters = TeamParameters (team);
    parameters.Set ("identifier", fmt::Plist::MakeString (identifier));
    parameters.Set ("name", fmt::Plist::MakeString (name));
    reply = Call ("ios/addApplicationGroup.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Result<AppGroup>::Fail (reply.error);
    }
    entry = reply.value.Get ("applicationGroup");
    if (entry == nullptr)
    {
        return rt::Result<AppGroup>::Fail (PortalError ("Apple did not return the new app group"));
    }
    group.id         = rt::String::From (entry->GetString ("applicationGroup"));
    group.identifier = rt::String::From (entry->GetString ("identifier"));
    group.name       = rt::String::From (entry->GetString ("name"));
    return rt::Result<AppGroup>::Ok (rt::Move (group));
}

rt::Status
DevPortal::AssignAppGroups (rt::StrView team, rt::StrView app_id, const rt::Vec<rt::String> & group_ids)
{
    fmt::Plist             parameters;
    fmt::Plist             groups;
    rt::Result<fmt::Plist> reply;
    usize                  i;

    groups = fmt::Plist::MakeArray ();
    for (i = 0; i < group_ids.Size (); i++)
    {
        groups.Push (fmt::Plist::MakeString (group_ids[i].View ()));
    }
    parameters = TeamParameters (team);
    parameters.Set ("appIdId", fmt::Plist::MakeString (app_id));
    parameters.Set ("applicationGroups", rt::Move (groups));
    reply = Call ("ios/assignApplicationGroupToAppId.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Status::Fail (reply.error);
    }
    return rt::Status::Ok ();
}

rt::Result<rt::Bytes>
DevPortal::DownloadProfile (rt::StrView team, rt::StrView app_id)
{
    fmt::Plist             parameters;
    rt::Result<fmt::Plist> reply;
    const fmt::Plist *     profile;
    const rt::Bytes *      encoded;

    parameters = TeamParameters (team);
    parameters.Set ("appIdId", fmt::Plist::MakeString (app_id));
    reply = Call ("ios/downloadTeamProvisioningProfile.action", rt::Move (parameters));
    if (reply.Failed ())
    {
        return rt::Result<rt::Bytes>::Fail (reply.error);
    }
    profile = reply.value.Get ("provisioningProfile");
    encoded = profile != nullptr ? profile->GetData ("encodedProfile") : nullptr;
    if (encoded == nullptr)
    {
        return rt::Result<rt::Bytes>::Fail (PortalError ("Apple returned no provisioning profile"));
    }
    return rt::Result<rt::Bytes>::Ok (rt::BytesClone (*encoded));
}

}        // namespace apple

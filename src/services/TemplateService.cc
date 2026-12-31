#include "services/TemplateService.h"
#include "util/Errors.h"
#include <json/json.h>
#include <sstream>

namespace acadia
{

Template TemplateService::create(const Template& t, const std::string& actor_user_id)
{
    Template copy = t;
    copy.created_by = actor_user_id;
    auto created = repo_.create(copy);
    audit_repo_.log(actor_user_id, "template.created", "template", created.id, "{}");
    return created;
}

Template TemplateService::get(const std::string& id)
{
    auto opt = repo_.find_by_id(id);
    if (!opt)
        throw NotFoundError("template " + id);
    return *opt;
}

std::vector<Template> TemplateService::list(bool include_archived)
{
    return repo_.list(include_archived);
}

Template TemplateService::update(const Template& t, const std::string& actor_user_id)
{
    repo_.update(t);
    audit_repo_.log(actor_user_id, "template.updated", "template", t.id, "{}");
    return get(t.id);
}

void TemplateService::archive(const std::string& id, const std::string& actor_user_id)
{
    repo_.archive(id);
    audit_repo_.log(actor_user_id, "template.archived", "template", id, "{}");
}

void TemplateService::remove(const std::string& id, const std::string& actor_user_id)
{
    repo_.remove(id);
    audit_repo_.log(actor_user_id, "template.deleted", "template", id, "{}");
}

std::string TemplateService::instantiate_to_json(const std::string& template_id)
{
    auto tpl = get(template_id);
    // BUG-040: build the draft with jsoncpp so quotes/special chars in the
    // template name/description cannot break the JSON.
    Json::Value root(Json::objectValue);
    root["name"] = tpl.name + " (copy)";
    root["description"] = tpl.description;
    root["mode"] = tpl.mode;
    auto parse = [](const std::string& j, Json::Value& out) {
        if (j.empty()) return;
        Json::CharReaderBuilder rb; std::string errs; std::istringstream ss(j);
        Json::parseFromStream(rb, ss, &out, &errs);
    };
    Json::Value cc(Json::objectValue), mods(Json::arrayValue);
    parse(tpl.common_config_json, cc);
    parse(tpl.modules_json, mods);
    root["common_config"] = cc;
    root["modules"] = mods;
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    return Json::writeString(w, root);
}

} // namespace acadia

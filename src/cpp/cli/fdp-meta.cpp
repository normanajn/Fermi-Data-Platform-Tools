// fdp-meta - MetaCat / AmSC catalog metadata for FDP files.
#include "common_cli.hpp"

#include <fdp/metacat.hpp>

#include <boost/json.hpp>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

using namespace fdp;
using namespace fdp::cli;
namespace bj = boost::json;

namespace {

const char *kCommands =
    "Commands:\n"
    "  version                       MetaCat server version\n"
    "  login [-u USER]               exchange an htgettoken token for a MetaCat session\n"
    "  logout | whoami               remove / show the stored MetaCat session\n"
    "  namespaces                    list namespaces\n"
    "  datasets [NS_PATTERN]         list datasets (glob on the namespace)\n"
    "  dataset NS:NAME               show a dataset\n"
    "  files NS:NAME                 list the files of a dataset\n"
    "  show NS:NAME | fid:ID         show a file's record and metadata\n"
    "  find PATH                     find the MetaCat record(s) of a storage path\n"
    "  query 'MQL'                   run an MQL query\n"
    "  generate                      build declaration JSON for a local or remote directory\n"
    "  validate                      check declaration JSON against MetaCat/AmSC rules\n"
    "  declare                       declare files (creating namespace and dataset if missing)\n"
    "  update                        update metadata of declared files from JSON";

std::string slurp(const std::string &path) {
    if (path == "-") {
        std::ostringstream ss;
        ss << std::cin.rdbuf();
        return ss.str();
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Error(ErrorCode::NotFound, "cannot read " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void pretty(std::ostream &os, const bj::value &v, int indent = 0) {
    std::string pad(static_cast<size_t>(indent), ' ');
    if (v.is_object()) {
        const auto &o = v.as_object();
        if (o.empty()) {
            os << "{}";
            return;
        }
        os << "{\n";
        size_t i = 0;
        for (const auto &kv : o) {
            os << pad << "  " << bj::serialize(bj::value(kv.key())) << ": ";
            pretty(os, kv.value(), indent + 2);
            os << (++i < o.size() ? ",\n" : "\n");
        }
        os << pad << "}";
    } else if (v.is_array()) {
        const auto &a = v.as_array();
        if (a.empty()) {
            os << "[]";
            return;
        }
        os << "[\n";
        for (size_t i = 0; i < a.size(); ++i) {
            os << pad << "  ";
            pretty(os, a[i], indent + 2);
            os << (i + 1 < a.size() ? ",\n" : "\n");
        }
        os << pad << "]";
    } else {
        os << bj::serialize(v);
    }
}

void print_json(const std::string &text) {
    pretty(std::cout, bj::parse(text));
    std::cout << "\n";
}

std::string str(const bj::object &o, const char *k) {
    auto it = o.find(k);
    if (it == o.end() || it->value().is_null()) return "";
    return it->value().is_string() ? std::string(it->value().as_string().data(), it->value().as_string().size()) : bj::serialize(it->value());
}

int report_problems(const std::vector<amsc::Problem> &problems) {
    int fatal = 0;
    for (const auto &p : problems) {
        std::cerr << (p.fatal ? "error:   " : "warning: ") << p.item << ": " << p.message << "\n";
        fatal += p.fatal;
    }
    return fatal;
}

}  // namespace

int main(int argc, char **argv) {
    return run("fdp-meta", [&]() {
        Common c;
        std::vector<std::string> args;
        std::string user, ns, dataset, data_dir, remote_dir, remote_path, extension, description, outfile;
        std::string metadatafile, datasetmetadata, dataset_description, owner_role, inputfile, mode = "update";
        int nsubdirs = 0;
        bool ignore_bad = false, fix_bad = false, dry_run = false, with_meta = false, no_sha256 = false,
             no_recursive = false, force = false;
        auto visible = common_options(c, false);
        po::options_description m("MetaCat options");
        m.add_options()
            ("user,u", po::value(&user)->value_name("USER"), "login: MetaCat user name (default: metacat.username or $USER)")
            ("namespace", po::value(&ns)->value_name("NS"), "MetaCat namespace")
            ("dataset", po::value(&dataset)->value_name("NAME"), "dataset name (within --namespace)")
            ("data-directory", po::value(&data_dir)->value_name("DIR|URL"),
             "generate: local directory, or a remote path/URL on FDP (relative: under fdp-pwd if not local)")
            ("remote-path", po::value(&remote_path)->value_name("PATH"),
             "generate (local): storage path that DIR corresponds to (relative: under fdp-pwd; default: DIR if under /amsc)")
            ("extension", po::value(&extension)->value_name(".EXT"), "generate: only files with this extension")
            ("nsubdirs", po::value(&nsubdirs)->value_name("N"), "generate: include the last N directories in names")
            ("ignore-bad-files", po::bool_switch(&ignore_bad), "generate: skip files with invalid names")
            ("fix-bad-files", po::bool_switch(&fix_bad), "generate: replace invalid name characters with '_'")
            ("description", po::value(&description)->value_name("TEXT"), "generate: AmSC.common.description for files")
            ("no-sha256", po::bool_switch(&no_sha256), "generate (remote): do not read files to compute sha256")
            ("no-recursive", po::bool_switch(&no_recursive), "generate: only the top directory")
            ("outfile,o", po::value(&outfile)->value_name("FILE"), "generate: output file (default: stdout)")
            ("metadatafile", po::value(&metadatafile)->value_name("FILE"), "declare/validate: file declarations (JSON array)")
            ("datasetmetadata", po::value(&datasetmetadata)->value_name("FILE"), "declare/validate: dataset metadata (JSON object)")
            ("dataset-description", po::value(&dataset_description)->value_name("TEXT"), "declare: description for a new dataset")
            ("owner-role", po::value(&owner_role)->value_name("ROLE"), "declare: owner role for a new namespace")
            ("inputfile", po::value(&inputfile)->value_name("FILE"), "update: JSON array of {namespace, name, metadata}")
            ("update-mode", po::value(&mode)->value_name("update|replace"), "update: merge (default) or replace metadata")
            ("with-metadata", po::bool_switch(&with_meta), "files/query: include metadata")
            ("dry-run,n", po::bool_switch(&dry_run), "declare: let MetaCat validate without storing")
            ("force", po::bool_switch(&force), "declare: proceed despite validation errors");
        visible.add(m);
        po::options_description hidden;
        hidden.add_options()("arg", po::value(&args));
        po::positional_options_description pos;
        pos.add("arg", -1);
        po::variables_map vm;
        std::string desc = std::string("MetaCat metadata for the Fermi Data Platform (AmSC catalog).\n\n") + kCommands;
        if (!parse(argc, argv, "fdp-meta", "COMMAND [ARGS] [options]", desc.c_str(), visible, pos, hidden, vm))
            return 0;
        if (args.empty()) throw po::error("no COMMAND given");
        std::string cmd = args[0];
        args.erase(args.begin());
        auto need = [&](size_t n, const char *what) {
            if (args.size() < n) throw po::error(std::string(cmd) + ": missing " + what);
        };
        auto client = make_client(c);
        MetaCat mc(client->config(), client->tokens());

        if (cmd == "version") {
            std::cout << mc.server_version() << "\n";
        } else if (cmd == "login") {
            auto s = mc.login(user, c.role);
            std::cout << "logged in to MetaCat as " << s.user << (s.expires ? ", session expires " + format_time_utc(s.expires) : "")
                      << "\n";
        } else if (cmd == "logout") {
            std::cout << (mc.logout() ? "logged out\n" : "no MetaCat session stored\n");
        } else if (cmd == "whoami") {
            auto s = mc.session();
            if (!s) {
                std::cout << "not logged in\n";
                return static_cast<int>(ErrorCode::Auth);
            }
            std::cout << "user:    " << s->user << "\nexpires: " << (s->expires ? format_time_utc(s->expires) : "?") << "  ("
                      << human_duration(s->seconds_left()) << " left)\nfile:    " << s->token_file << "\n";
            return s->seconds_left() > 0 ? 0 : static_cast<int>(ErrorCode::Auth);
        } else if (cmd == "namespaces") {
            std::string j = mc.namespaces();
            if (c.json) {
                std::cout << j << "\n";
            } else {
                auto parsed1 = bj::parse(j);
                for (const auto &n : parsed1.as_array()) {
                    const auto &o = n.as_object();
                    std::string owner = str(o, "owner_role").empty() ? str(o, "owner_user") : "role:" + str(o, "owner_role");
                    std::cout << std::left << std::setw(28) << str(o, "name") << std::setw(24) << owner << str(o, "description")
                              << "\n";
                }
            }
        } else if (cmd == "datasets") {
            std::string j = mc.datasets(args.empty() ? "" : args[0]);
            if (c.json) {
                std::cout << j << "\n";
            } else {
                auto parsed2 = bj::parse(j);
                for (const auto &d : parsed2.as_array()) {
                    const auto &o = d.as_object();
                    std::cout << std::left << std::setw(48) << (str(o, "namespace") + ":" + str(o, "name")) << std::right
                              << std::setw(8) << str(o, "file_count") << "  " << str(o, "description") << "\n";
                }
            }
        } else if (cmd == "dataset") {
            need(1, "NS:NAME");
            print_json(mc.dataset(args[0]));
        } else if (cmd == "files") {
            need(1, "NS:NAME");
            std::string j = mc.dataset_files(args[0], with_meta || c.json);
            if (c.json || with_meta) {
                print_json(j);
            } else {
                auto parsed3 = bj::parse(j);
                for (const auto &f : parsed3.as_array()) {
                    const auto &o = f.as_object();
                    std::cout << std::left << std::setw(60) << (str(o, "namespace") + ":" + str(o, "name")) << std::right
                              << std::setw(10) << human_size(std::atoll(str(o, "size").c_str())) << "\n";
                }
            }
        } else if (cmd == "show") {
            need(1, "NS:NAME or fid:ID");
            print_json(mc.file(args[0], true, true, true));
        } else if (cmd == "find") {
            need(1, "PATH");
            std::string j = mc.find_by_path(client->location(args[0]).path);
            if (bj::parse(j).as_array().empty()) {
                std::cerr << "fdp-meta: no MetaCat record for " << client->location(args[0]).path << "\n";
                return static_cast<int>(ErrorCode::NotFound);
            }
            print_json(j);
        } else if (cmd == "query") {
            need(1, "MQL");
            std::string mql;
            for (const auto &a : args) mql += (mql.empty() ? "" : " ") + a;
            std::string j = mc.query(mql, with_meta || c.json, ns);
            if (c.json || with_meta) {
                print_json(j);
            } else {
                auto parsed4 = bj::parse(j);
                for (const auto &f : parsed4.as_array()) {
                    const auto &o = f.as_object();
                    std::cout << str(o, "namespace") << ":" << str(o, "name") << "\n";
                }
            }
        } else if (cmd == "generate") {
            if (data_dir.empty() || ns.empty() || dataset.empty())
                throw po::error("generate needs --data-directory, --namespace and --dataset");
            if (ignore_bad && fix_bad) throw po::error("--ignore-bad-files and --fix-bad-files are mutually exclusive");
            amsc::GenerateOptions g;
            g.namespace_name = ns;
            g.dataset = dataset;
            g.extension = extension;
            g.description = description;
            g.nsubdirs = nsubdirs;
            g.bad_names = fix_bad ? amsc::BadNames::Fix : ignore_bad ? amsc::BadNames::Ignore : amsc::BadNames::Abort;
            g.recursive = !no_recursive;
            g.sha256 = !no_sha256;
            g.remote_path = remote_path.empty() ? "" : client->location(remote_path).path;
            bool tty = stderr_is_tty() && !c.quiet;
            g.progress = [&](const std::string &f, int i, int n) {
                if (tty) std::cerr << "\r[" << i << "/" << n << "] " << f.substr(f.find_last_of('/') + 1) << "\033[K" << std::flush;
                return true;
            };
            // A local directory wins; otherwise /amsc/... and relative paths
            // (under the fdp-cd directory) are remote.
            bool remote = Location::looks_remote(data_dir) ||
                          (!std::filesystem::is_directory(data_dir) &&
                           (data_dir.rfind(client->config().base_path, 0) == 0 || data_dir[0] != '/'));
            auto res = remote ? amsc::generate_remote(*client, data_dir, g)
                              : amsc::generate_local(client->config(), data_dir, g);
            if (tty) std::cerr << "\r\033[K";
            for (const auto &s : res.skipped) std::cerr << "skipped (invalid name): " << s << "\n";
            for (const auto &s : res.renamed) std::cerr << "renamed: " << s << "\n";
            if (!res.bad.empty()) {
                std::cerr << "fdp-meta: " << res.bad.size()
                          << " file name(s) contain characters outside a-z A-Z 0-9 - . _ / :\n";
                for (const auto &b : res.bad) std::cerr << "  " << b << "\n";
                std::cerr << "use --ignore-bad-files or --fix-bad-files; no metadata generated\n";
                return static_cast<int>(ErrorCode::Usage);
            }
            std::ostringstream os;
            pretty(os, bj::parse(res.files_json));
            os << "\n";
            if (outfile.empty() || outfile == "-") {
                std::cout << os.str();
            } else {
                std::ofstream out(outfile);
                out << os.str();
                if (!out) throw Error(ErrorCode::Generic, "cannot write " + outfile);
            }
            if (!c.quiet) std::cerr << "generated metadata for " << res.count << " file(s)"
                                    << (outfile.empty() ? "" : " -> " + outfile) << "\n";
            report_problems(amsc::validate(ns, "", ""));
        } else if (cmd == "validate") {
            if (metadatafile.empty() && datasetmetadata.empty()) throw po::error("validate needs --metadatafile and/or --datasetmetadata");
            auto problems = amsc::validate(ns, metadatafile.empty() ? "" : slurp(metadatafile),
                                           datasetmetadata.empty() ? "" : slurp(datasetmetadata));
            int fatal = report_problems(problems);
            if (!c.quiet) std::cerr << (fatal ? "invalid" : "ok") << " (" << fatal << " error(s), "
                                    << problems.size() - static_cast<size_t>(fatal) << " warning(s))\n";
            return fatal ? static_cast<int>(ErrorCode::Usage) : 0;
        } else if (cmd == "declare") {
            if (ns.empty() || dataset.empty() || metadatafile.empty())
                throw po::error("declare needs --namespace, --dataset and --metadatafile");
            std::string files = slurp(metadatafile);
            std::string dsmeta = datasetmetadata.empty() ? "" : slurp(datasetmetadata);
            int fatal = report_problems(amsc::validate(ns, files, dsmeta));
            if (fatal && !force) {
                std::cerr << "fdp-meta: " << fatal << " validation error(s); fix them or use --force\n";
                return static_cast<int>(ErrorCode::Usage);
            }
            std::string did = ns + ":" + dataset;
            try {
                mc.get_namespace(ns);
            } catch (const Error &e) {
                if (e.code() != ErrorCode::NotFound) throw;
                if (dry_run) {
                    std::cout << "would create namespace " << ns << "\n";
                } else {
                    mc.create_namespace(ns, owner_role, "");
                    std::cout << "created namespace " << ns << "\n";
                }
            }
            bool have_ds = true;
            try {
                mc.dataset(did);
            } catch (const Error &e) {
                if (e.code() != ErrorCode::NotFound) throw;
                have_ds = false;
            }
            if (!have_ds) {
                if (dsmeta.empty()) {
                    // Default dataset metadata from the files' common directory.
                    // The longest common directory of every file, not the
                    // first file's directory (results/a/x.h5 sorts before
                    // results/b.h5 in a recursive generate).
                    std::string loc;
                    bool any = false;
                    bj::value parsed = bj::parse(files);   // must outlive the loop
                    for (const auto &f : parsed.as_array()) {
                        auto md = f.as_object().find("metadata");
                        if (md == f.as_object().end()) continue;
                        std::string p = str(md->value().as_object(), "fn.path");
                        std::string dir = p.substr(0, p.find_last_of('/'));
                        if (!any) {
                            loc = dir;
                            any = true;
                            continue;
                        }
                        while (!loc.empty() && !(dir == loc || dir.compare(0, loc.size() + 1, loc + "/") == 0))
                            loc = loc.substr(0, loc.find_last_of('/'));
                    }
                    dsmeta = amsc::dataset_metadata(client->config(), dataset, dataset_description, loc.empty() ? "/" : loc);
                }
                if (dry_run) {
                    std::cout << "would create dataset " << did << "\n";
                } else {
                    mc.create_dataset(did, dsmeta, dataset_description);
                    std::cout << "created dataset " << did << "\n";
                }
            } else if (!dsmeta.empty() && !dry_run) {
                mc.update_dataset(did, dsmeta, "update", dataset_description);
                std::cout << "updated dataset metadata of " << did << "\n";
            }
            if (dry_run && !have_ds) {
                std::cout << "would declare " << bj::parse(files).as_array().size() << " file(s) into " << did << "\n";
                return 0;
            }
            std::string out = mc.declare_files(did, files, dry_run);
            auto arr = bj::parse(out).as_array();
            if (c.json) std::cout << out << "\n";
            else std::cout << (dry_run ? "validated " : "declared ") << arr.size() << " file(s) into " << did << "\n";
        } else if (cmd == "update") {
            if (inputfile.empty()) throw po::error("update needs --inputfile");
            auto arr = bj::parse(slurp(inputfile));
            if (!arr.is_array()) throw Error(ErrorCode::Usage, "--inputfile must hold a JSON array");
            int n = 0;
            for (const auto &f : arr.as_array()) {
                const auto &o = f.as_object();
                std::string fns = str(o, "namespace").empty() ? ns : str(o, "namespace");
                bj::array which;
                bj::object spec;
                if (!str(o, "fid").empty()) spec["fid"] = str(o, "fid");
                else {
                    spec["namespace"] = fns;
                    spec["name"] = str(o, "name");
                }
                which.push_back(spec);
                auto md = o.find("metadata");
                if (md == o.end()) continue;
                mc.update_file_meta(bj::serialize(which), bj::serialize(md->value()), mode);
                ++n;
            }
            std::cout << "updated metadata of " << n << " file(s)\n";
        } else {
            throw po::error("unknown command '" + cmd + "'");
        }
        return 0;
    });
}

package config

import (
	"fmt"
	"os"
	"strings"

	"gopkg.in/yaml.v3"
)

type ServerConfig struct {
	Port          int    `yaml:"port"`
	AdminTokenEnv string `yaml:"admin_token_env"`
}

type AuthConfig struct {
	JWTSecretEnv string `yaml:"jwt_secret_env"`
	JWTAlgorithm string `yaml:"jwt_algorithm"`
}

type RouteConfig struct {
	ServiceName  string            `yaml:"-"` // populated during validation
	Path         string            `yaml:"path"`
	Method       string            `yaml:"method"`
	Target       string            `yaml:"target"`
	AuthRequired bool              `yaml:"auth_required"`
	PathParams   map[string]string `yaml:"path_params,omitempty"`
	TimeoutMs    int               `yaml:"timeout_ms,omitempty"`
}

type ServiceConfig struct {
	Name             string        `yaml:"name"`
	Transport        string        `yaml:"transport"`
	Address          string        `yaml:"address"`
	DefaultTimeoutMs int           `yaml:"default_timeout_ms"`
	Routes           []RouteConfig `yaml:"routes"`
}

type GatewayConfig struct {
	Server   ServerConfig    `yaml:"server"`
	Auth     AuthConfig      `yaml:"auth"`
	Services []ServiceConfig `yaml:"services"`
}

var (
	AllowedMethods    = []string{"GET", "POST", "PUT", "DELETE", "PATCH", "HEAD", "OPTIONS"}
	AllowedTransports = []string{"grpc_reflect", "rest", "broker"}
)

func isValidMethod(m string) bool {
	for _, a := range AllowedMethods {
		if strings.EqualFold(m, a) {
			return true
		}
	}
	return false
}

func isValidTransport(t string) bool {
	for _, a := range AllowedTransports {
		if t == a {
			return true
		}
	}
	return false
}

func (cfg *GatewayConfig) Validate() error {
	if cfg.Server.Port == 0 {
		cfg.Server.Port = 8080
	}

	if cfg.Auth.JWTAlgorithm == "" {
		cfg.Auth.JWTAlgorithm = "RS256"
	}

	for i := range cfg.Services {
		svc := &cfg.Services[i]

		if svc.Name == "" {
			return fmt.Errorf("services[%d]: name is required", i)
		}
		if svc.Address == "" {
			return fmt.Errorf("services[%d] %q: address is required", i, svc.Name)
		}
		if svc.Transport == "" {
			return fmt.Errorf("services[%d] %q: transport is required", i, svc.Name)
		}
		if !isValidTransport(svc.Transport) {
			return fmt.Errorf("services[%d] %q: invalid transport %q (allowed: %v)", i, svc.Name, svc.Transport, AllowedTransports)
		}
		if svc.DefaultTimeoutMs <= 0 {
			svc.DefaultTimeoutMs = 3000
		}

		for j := range svc.Routes {
			rt := &svc.Routes[j]

			rt.ServiceName = svc.Name

			if rt.Method == "" {
				return fmt.Errorf("services[%d] %q.routes[%d]: method is required", i, svc.Name, j)
			}
			if !isValidMethod(rt.Method) {
				return fmt.Errorf("services[%d] %q.routes[%d]: invalid method %q (allowed: %v)", i, svc.Name, j, rt.Method, AllowedMethods)
			}
			if rt.Path == "" {
				return fmt.Errorf("services[%d] %q.routes[%d]: path is required", i, svc.Name, j)
			}
			if rt.Target == "" {
				return fmt.Errorf("services[%d] %q.routes[%d]: target is required", i, svc.Name, j)
			}

			if rt.TimeoutMs <= 0 {
				rt.TimeoutMs = svc.DefaultTimeoutMs
			}
		}
	}

	return nil
}

func Load(path string) (*GatewayConfig, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, fmt.Errorf("read config: %w", err)
	}

	var cfg GatewayConfig
	if err := yaml.Unmarshal(data, &cfg); err != nil {
		return nil, fmt.Errorf("parse config: %w", err)
	}

	if err := cfg.Validate(); err != nil {
		return nil, fmt.Errorf("validate config: %w", err)
	}

	if env := cfg.Auth.JWTSecretEnv; env != "" {
		if _, ok := os.LookupEnv(env); !ok {
			return nil, fmt.Errorf("env %s (jwt_secret_env) not set", env)
		}
	}

	if env := cfg.Server.AdminTokenEnv; env != "" {
		if _, ok := os.LookupEnv(env); !ok {
			return nil, fmt.Errorf("env %s (admin_token_env) not set", env)
		}
	}

	return &cfg, nil
}

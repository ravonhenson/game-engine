mock_provider "aws" {
  mock_data "aws_servicequotas_service_quota" {
    defaults = { value = 12 }
  }
  mock_data "aws_ami" {
    defaults = { id = "ami-0123456789abcdef0" }
  }
}

variables {
  account_id    = "123456789012"
  operator_cidr = "192.0.2.1/32"
  zone          = "us-east-2a"
  public_key    = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
}

run "isolated_lab" {
  assert {
    condition = (
      length(output.lab.hosts) == 3 && output.lab.region == "us-east-2" &&
      length(aws_vpc_security_group_ingress_rule.link_test) == 0 &&
      length(aws_vpc_security_group_egress_rule.link_test) == 0 &&
      aws_placement_group.lab.strategy == "spread" && aws_placement_group.lab.spread_level == "rack" &&
      alltrue([for i, host in aws_instance.host :
        host.placement_group == aws_placement_group.lab.name &&
        host.subnet_id == aws_subnet.lab.id &&
        host.instance_type == "c7i.xlarge" &&
        host.instance_initiated_shutdown_behavior == "terminate" &&
        host.metadata_options[0].http_tokens == "required" &&
        strcontains(host.user_data, "--on-active=60m") &&
        host.root_block_device[0].encrypted && host.root_block_device[0].delete_on_termination &&
        host.vpc_security_group_ids == toset([
          aws_security_group.lab["management"].id,
          aws_security_group.lab[i == 0 ? "server" : "worker"].id
        ])
      ])
    )
    error_message = "Expected one server and two workers on separate racks in the same subnet."
  }
  assert {
    condition = (
      aws_vpc_security_group_ingress_rule.ssh.cidr_ipv4 == var.operator_cidr &&
      aws_vpc_security_group_ingress_rule.match.security_group_id == aws_security_group.lab["server"].id &&
      aws_vpc_security_group_ingress_rule.match.referenced_security_group_id == aws_security_group.lab["worker"].id &&
      aws_vpc_security_group_ingress_rule.match.ip_protocol == "udp" &&
      aws_vpc_security_group_ingress_rule.match.from_port == 4040 &&
      aws_vpc_security_group_ingress_rule.match.to_port == 4040
    )
    error_message = "Only the workers may initiate UDP traffic to port 4040."
  }
}

run "reject_broad_ssh" {
  command = plan
  variables {
    operator_cidr = "0.0.0.0/0"
  }
  expect_failures = [var.operator_cidr]
}

run "reject_long_lab" {
  command = plan
  variables {
    shutdown_minutes = 600
  }
  expect_failures = [var.shutdown_minutes]
}

run "extra_worker" {
  variables {
    worker_hosts = 3
    link_test    = true
  }
  override_data {
    target = data.aws_servicequotas_service_quota.standard
    values = { value = 16 }
  }
  assert {
    condition     = length(output.lab.hosts) == 4 && aws_instance.host[3].tags.Name == "siege-worker-3"
    error_message = "Expected one server and three workers."
  }
  assert {
    condition = (
      output.lab.link_test && strcontains(aws_instance.host[0].user_data, "install --no-install-recommends iperf3") &&
      aws_vpc_security_group_ingress_rule.link_test[0].referenced_security_group_id == aws_security_group.lab["worker"].id &&
      aws_vpc_security_group_egress_rule.link_test[0].referenced_security_group_id == aws_security_group.lab["server"].id &&
      aws_vpc_security_group_ingress_rule.link_test[0].from_port == 5201 &&
      aws_vpc_security_group_ingress_rule.link_test[0].to_port == 5203
    )
    error_message = "The optional link test must stay between lab security groups."
  }
}

run "extra_worker_needs_quota" {
  command = plan
  variables {
    worker_hosts = 3
  }
  expect_failures = [aws_vpc.lab]
}

run "reject_small_quota" {
  command = plan
  override_data {
    target = data.aws_servicequotas_service_quota.standard
    values = { value = 5 }
  }
  expect_failures = [aws_vpc.lab]
}
